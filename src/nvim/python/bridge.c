#include "nvim/python/bridge.h"

#include <assert.h>
#include <limits.h>
#include <string.h>
#include <uv.h>

#include "nvim/api/autocmd.h"
#include "nvim/api/keysets_defs.h"
#include "nvim/api/private/dispatch.h"
#include "nvim/api/private/helpers.h"
#include "nvim/api/vim.h"
#include "nvim/autocmd.h"
#include "nvim/event/loop.h"
#include "nvim/event/multiqueue.h"
#include "nvim/ex_getln.h"
#include "nvim/globals.h"
#include "nvim/highlight_defs.h"
#include "nvim/main.h"
#include "nvim/mapping.h"
#include "nvim/memory.h"
#include "nvim/message.h"

#include "python_api_bridge.generated.h"

static uv_mutex_t worker_events_mutex;
static MultiQueue *worker_events;
static bool accepting_callbacks;

bool python_native_init_queue(void)
{
  if (uv_mutex_init(&worker_events_mutex) != 0) {
    return false;
  }
  worker_events = multiqueue_new(NULL, NULL);
  accepting_callbacks = true;
  return true;
}

static void python_native_forward_worker_events(void **argv)
{
  (void)argv;
  uv_mutex_lock(&worker_events_mutex);
  multiqueue_move_events(main_loop.events, worker_events);
  uv_mutex_unlock(&worker_events_mutex);
}

void python_native_close_queue(void)
{
  // Move accepted work to the editor queue before event_teardown() drains it.
  uv_mutex_lock(&worker_events_mutex);
  accepting_callbacks = false;
  multiqueue_move_events(main_loop.events, worker_events);
  uv_mutex_unlock(&worker_events_mutex);
}

void python_native_destroy_queue(void)
{
  assert(multiqueue_empty(worker_events));
  multiqueue_free(worker_events);
  uv_mutex_destroy(&worker_events_mutex);
}

bool python_native_enqueue(void (*handler)(void **), void *data, bool on_editor_thread)
{
  uv_mutex_lock(&worker_events_mutex);
  if (!accepting_callbacks || (on_editor_thread && (exiting || main_loop.closing))) {
    uv_mutex_unlock(&worker_events_mutex);
    return false;
  }

  if (on_editor_thread) {
    multiqueue_put(main_loop.events, handler, data);
  } else {
    bool needs_wakeup = multiqueue_empty(worker_events);
    multiqueue_put(worker_events, handler, data);
    if (needs_wakeup) {
      loop_schedule_fast(&main_loop, event_create(python_native_forward_worker_events, NULL));
    }
  }
  uv_mutex_unlock(&worker_events_mutex);
  return true;
}

void python_native_emit(const char *text, bool is_error)
{
  if (is_error) {
    emsg_multiline(text, "python_error", HLF_E, true);
  } else {
    msg_keep(text, 0, false, true);
  }
}

PythonNativeValue python_native_read_value(const Object *object)
{
  switch (object->type) {
  case kObjectTypeNil:
  case kObjectTypeUnset:
    return (PythonNativeValue){ .type = kPythonNativeNil };
  case kObjectTypeBoolean:
    return (PythonNativeValue){ .type = kPythonNativeBoolean, .data.boolean = object->data.boolean };
  case kObjectTypeInteger:
  case kObjectTypeBuffer:
  case kObjectTypeWindow:
  case kObjectTypeTabpage:
    return (PythonNativeValue){ .type = kPythonNativeInteger, .data.integer = object->data.integer };
  case kObjectTypeFloat:
    return (PythonNativeValue){ .type = kPythonNativeFloat, .data.floating = object->data.floating };
  case kObjectTypeString:
    return (PythonNativeValue){
      .type = kPythonNativeString,
      .data.string = { .data = object->data.string.data, .size = object->data.string.size },
    };
  case kObjectTypeArray:
    return (PythonNativeValue){ .type = kPythonNativeArray, .data.size = object->data.array.size };
  case kObjectTypeDict:
    return (PythonNativeValue){ .type = kPythonNativeDict, .data.size = object->data.dict.size };
  case kObjectTypeLuaRef:
    return (PythonNativeValue){ .type = kPythonNativeLuaRef };
  }
  abort();
}

const Object *python_native_array_item(const Object *object, size_t index)
{
  return &object->data.array.items[index];
}

const Object *python_native_dict_item(const Object *object, size_t index, PythonNativeString *key)
{
  const KeyValuePair *entry = &object->data.dict.items[index];
  *key = (PythonNativeString){ .data = entry->key.data, .size = entry->key.size };
  return &entry->value;
}

int64_t python_native_create_user_autocmd(const char *pattern, void *callback,
                                         PythonNativeErrorReceiver receive_error)
{
  if (exiting) {
    receive_error("Cannot register a Python autocommand during shutdown");
    return 0;
  }
  size_t length = strlen(pattern);
  if (length == 0 || length > INT_MAX) {
    receive_error("Invalid User autocommand pattern length");
    return 0;
  }

  int64_t id = autocmd_next_id();
  Callback handler = CALLBACK_NONE;
  AutoCmd *ac;
  Error err = ERROR_INIT;
  TRY_WRAP(&err, {
    ac = autocmd_register(id, EVENT_USER, pattern, (int)length, AUGROUP_DEFAULT, false,
                          false, NULL, NULL, &handler);
  });
  if (ERROR_SET(&err)) {
    if (ac != NULL) {
      autocmd_delete_id(id);
    }
    receive_error(err.msg);
    api_clear_error(&err);
    return 0;
  }
  if (ac == NULL) {
    receive_error("Failed to register User autocommand");
    return 0;
  }

  ac->python_callback = callback;
  ac->python_user_autocmd = true;
  return id;
}

static Object autocmd_strings(PythonNativeAutocmdStrings strings, Arena *arena)
{
  if (strings.single != NULL) {
    return CSTR_AS_OBJ(strings.single);
  }
  if (strings.items == NULL) {
    return NIL;
  }
  Array values = arena_array(arena, strings.size);
  for (size_t i = 0; i < strings.size; i++) {
    ADD_C(values, CSTR_AS_OBJ(strings.items[i]));
  }
  return ARRAY_OBJ(values);
}

int64_t python_native_create_autocmd(PythonNativeAutocmdStrings events,
                                    const PythonNativeAutocmdOptions *options, void *callback,
                                    PythonNativeErrorReceiver receive_error)
{
  if (exiting) {
    receive_error("Cannot register a Python autocommand during shutdown");
    return 0;
  }
  Arena arena = ARENA_EMPTY;
  Dict(create_autocmd) opts = { .once = options->once, .nested = options->nested };
  Object pattern = autocmd_strings(options->pattern, &arena);
  if (pattern.type != kObjectTypeNil) {
    PUT_KEY(opts, create_autocmd, pattern, pattern);
  }
  if (options->command != NULL) {
    PUT_KEY(opts, create_autocmd, command, cstr_as_string(options->command));
  }
  if (options->desc != NULL) {
    PUT_KEY(opts, create_autocmd, desc, cstr_as_string(options->desc));
  }
  if (options->group_name != NULL) {
    opts.group = CSTR_AS_OBJ(options->group_name);
  } else if (options->has_group_id) {
    opts.group = INTEGER_OBJ(options->group_id);
  }
  if (options->has_buffer) {
    PUT_KEY(opts, create_autocmd, buf, options->buffer);
  }

  Object event = autocmd_strings(events, &arena);
  Error err = ERROR_INIT;
  int64_t id;
  TRY_WRAP(&err, {
    id = api_create_python_autocmd(event, &opts, callback, &arena, &err);
  });
  arena_mem_free(arena_finish(&arena));
  if (ERROR_SET(&err)) {
    if (id > 0) {
      autocmd_delete_id(id);
    }
    receive_error(err.msg);
    api_clear_error(&err);
    return 0;
  }
  return id;
}

bool python_native_del_autocmd(int64_t id, PythonNativeErrorReceiver receive_error)
{
  Error err = ERROR_INIT;
  nvim_del_autocmd(id, &err);
  if (ERROR_SET(&err)) {
    receive_error(err.msg);
    api_clear_error(&err);
    return false;
  }
  return true;
}

bool python_native_modify_keymap(const char *lhs, void *callback,
                                  PythonNativeErrorReceiver receive_error)
{
  if (callback != NULL && exiting) {
    receive_error("Cannot register a Python keymap during shutdown");
    return false;
  }
  Error err = ERROR_INIT;
  if (callback != NULL) {
    set_python_keymap(cstr_as_string(lhs), callback, &err);
  } else {
    Dict(keymap_del) opts = { .lhs = true };
    nvim_del_keymap(VIML_INTERNAL_CALL, cstr_as_string("n"), cstr_as_string(lhs), &opts, &err);
  }
  if (ERROR_SET(&err)) {
    receive_error(err.msg);
    api_clear_error(&err);
    return false;
  }
  return true;
}
