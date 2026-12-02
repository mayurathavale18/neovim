#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct object;

typedef void (*PythonNativeLineReceiver)(void *context, const char *data, size_t size,
                                         const char *error);

typedef void (*PythonNativeErrorReceiver)(const char *error);

typedef struct {
  const char *data;
  size_t size;
} PythonNativeString;

typedef enum {
  kPythonNativeNil,
  kPythonNativeBoolean,
  kPythonNativeInteger,
  kPythonNativeFloat,
  kPythonNativeString,
  kPythonNativeArray,
  kPythonNativeDict,
  kPythonNativeLuaRef,
} PythonNativeValueType;

typedef struct {
  PythonNativeValueType type;
  union {
    bool boolean;
    int64_t integer;
    double floating;
    PythonNativeString string;
    size_t size;
  } data;
} PythonNativeValue;

PythonNativeValue python_native_read_value(const struct object *object);
const struct object *python_native_array_item(const struct object *object, size_t index);
const struct object *python_native_dict_item(const struct object *object, size_t index,
                                             PythonNativeString *key);

typedef struct {
  const char *single;
  const char **items;
  size_t size;
} PythonNativeAutocmdStrings;

typedef struct {
  PythonNativeAutocmdStrings pattern;
  const char *command;
  const char *desc;
  const char *group_name;
  int group_id;
  int buffer;
  bool has_group_id;
  bool has_buffer;
  bool once;
  bool nested;
} PythonNativeAutocmdOptions;

bool python_native_init_queue(void);
void python_native_close_queue(void);
void python_native_destroy_queue(void);
bool python_native_enqueue(void (*handler)(void **), void *data, bool on_editor_thread);
void python_native_emit(const char *text, bool is_error);
int64_t python_native_create_user_autocmd(const char *pattern, void *callback,
                                         PythonNativeErrorReceiver receive_error);
int64_t python_native_create_autocmd(PythonNativeAutocmdStrings events,
                                    const PythonNativeAutocmdOptions *options, void *callback,
                                    PythonNativeErrorReceiver receive_error);
bool python_native_del_autocmd(int64_t id, PythonNativeErrorReceiver receive_error);
bool python_native_modify_keymap(const char *lhs, void *callback,
                                  PythonNativeErrorReceiver receive_error);
