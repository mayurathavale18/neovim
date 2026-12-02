#include <Python.h>

#include <limits.h>
#include <stdio.h>
#include <string.h>

#include "nvim/python/bridge.h"
#include "nvim/python/runtime.h"

static bool initialized = false;
static unsigned long editor_thread;
static PyThreadState *editor_state;
static bool releasing_callback;

static PyInterpreterState *python_native_current_interpreter(void)
{
#if PY_VERSION_HEX >= 0x03090000
  return PyInterpreterState_Get();
#else
  return PyThreadState_Get()->interp;
#endif
}

static void python_native_set_error(const char *error)
{
  PyErr_SetString(PyExc_RuntimeError, error);
}

static void python_native_receive_string(void *context, const char *data, size_t size,
                                         const char *error)
{
  PyObject **result = context;
  if (error != NULL) {
    python_native_set_error(error);
  } else if (size > (size_t)PY_SSIZE_T_MAX) {
    PyErr_SetString(PyExc_OverflowError, "Buffer line is too large for a Python string");
  } else {
    *result = PyUnicode_DecodeUTF8(data, (Py_ssize_t)size, "surrogateescape");
  }
}

static bool python_native_check_thread(void)
{
  if (PyThread_get_thread_ident() != editor_thread || !initialized) {
    python_native_set_error("Neovim APIs require the active editor thread");
    return false;
  }
  if (releasing_callback) {
    python_native_set_error("Neovim APIs are unavailable while releasing a callback");
    return false;
  }
  return true;
}

static PyObject *python_native_encode_string(PyObject *value)
{
  if (!PyUnicode_Check(value)) {
    PyErr_SetString(PyExc_TypeError, "Expected a Python str");
    return NULL;
  }
  return PyUnicode_AsEncodedString(value, "utf-8", "surrogateescape");
}

#include "python_api_bindings.generated.h"

static struct PyModuleDef vim_module = {
  .m_base = PyModuleDef_HEAD_INIT,
  .m_name = "vim",
  .m_size = -1,
  .m_methods = vim_methods,
};

static bool python_native_run(PyObject *context, void (*emit)(const char *, bool));

static void python_native_run_scheduled(void **argv)
{
  PyGILState_STATE gil = PyGILState_Ensure();
  PyObject *callback = argv[0];
  PyObject *context = Py_BuildValue("{s:O,s:O}", "callback", callback, "event", Py_None);
  Py_DECREF(callback);
  python_native_run(context, python_native_emit);
  PyGILState_Release(gil);
}

static PyObject *py_vim_schedule(PyObject *self, PyObject *callback)
{
  (void)self;
  if (python_native_current_interpreter() != PyInterpreterState_Main()) {
    python_native_set_error("vim.schedule requires the main Python interpreter");
    return NULL;
  }
  if (!PyCallable_Check(callback)) {
    PyErr_SetString(PyExc_TypeError, "vim.schedule expects a callable");
    return NULL;
  }

  Py_INCREF(callback);
  bool on_editor_thread = PyThread_get_thread_ident() == editor_thread;
  if (!python_native_enqueue(python_native_run_scheduled, callback, on_editor_thread)) {
    Py_DECREF(callback);
    python_native_set_error("Cannot schedule Python callbacks during shutdown");
    return NULL;
  }
  Py_RETURN_NONE;
}

static bool python_native_check_editor_callback(void)
{
  if (!python_native_check_thread()) {
    return false;
  }
  if (python_native_current_interpreter() != PyInterpreterState_Main()) {
    python_native_set_error("Python editor callbacks require the main interpreter");
    return false;
  }
  return true;
}

static PyObject *py_vim_create_user_autocmd(PyObject *self, PyObject *args)
{
  (void)self;
  const char *pattern;
  PyObject *callback;
  if (!python_native_check_editor_callback()
      || !PyArg_ParseTuple(args, "sO:create_user_autocmd", &pattern, &callback)) {
    return NULL;
  }
  if (!PyCallable_Check(callback)) {
    PyErr_SetString(PyExc_TypeError, "vim.create_user_autocmd expects a callable");
    return NULL;
  }

  Py_INCREF(callback);
  int64_t id = python_native_create_user_autocmd(pattern, callback, python_native_set_error);
  if (id == 0) {
    Py_DECREF(callback);
    return NULL;
  }
  PyObject *result = PyLong_FromLongLong(id);
  if (result == NULL) {
    python_native_del_autocmd(id, python_native_set_error);
  }
  return result;
}

static PyObject *py_vim_del_autocmd(PyObject *self, PyObject *arg)
{
  (void)self;
  if (!python_native_check_editor_callback()) {
    return NULL;
  }
  long long id = PyLong_AsLongLong(arg);
  if ((id == -1 && PyErr_Occurred()) || !python_native_del_autocmd(id, python_native_set_error)) {
    return NULL;
  }
  Py_RETURN_NONE;
}

static const char *python_native_autocmd_string(PyObject *value)
{
  Py_ssize_t size;
  const char *text = PyUnicode_AsUTF8AndSize(value, &size);
  if (text != NULL && (size > INT_MAX || memchr(text, '\0', (size_t)size) != NULL)) {
    PyErr_SetString(PyExc_ValueError, "Invalid autocommand string length or embedded NUL");
    return NULL;
  }
  return text;
}

static bool python_native_autocmd_strings(PyObject *value, PythonNativeAutocmdStrings *strings,
                                           PyObject **tuple)
{
  if (PyUnicode_Check(value)) {
    strings->single = python_native_autocmd_string(value);
    return strings->single != NULL;
  }
  if (!PyList_Check(value) && !PyTuple_Check(value)) {
    PyErr_SetString(PyExc_TypeError, "Expected a string, list, or tuple");
    return false;
  }
  *tuple = PySequence_Tuple(value);
  if (*tuple == NULL) {
    return false;
  }
  strings->size = (size_t)PyTuple_GET_SIZE(*tuple);
  // A non-null items pointer distinguishes an empty sequence from an omitted option.
  size_t capacity = strings->size == 0 ? 1 : strings->size;
  strings->items = PyMem_Calloc(capacity, sizeof(*strings->items));
  if (strings->items == NULL) {
    PyErr_NoMemory();
    return false;
  }
  for (size_t i = 0; i < strings->size; i++) {
    strings->items[i] = python_native_autocmd_string(PyTuple_GET_ITEM(*tuple, (Py_ssize_t)i));
    if (strings->items[i] == NULL) {
      return false;
    }
  }
  return true;
}

static bool python_native_autocmd_integer(PyObject *value, int *number)
{
  if (!PyLong_Check(value) || PyBool_Check(value)) {
    PyErr_SetString(PyExc_TypeError, "Expected an integer autocommand option");
    return false;
  }
  long result = PyLong_AsLong(value);
  if (result == -1 && PyErr_Occurred()) {
    return false;
  }
  if (result < INT_MIN || result > INT_MAX) {
    PyErr_SetString(PyExc_OverflowError, "Autocommand option is out of range");
    return false;
  }
  *number = (int)result;
  return true;
}

static PyObject *py_vim_nvim_create_autocmd(PyObject *self, PyObject *args)
{
  (void)self;
  PyObject *event;
  PyObject *opts;
  if (!python_native_check_editor_callback()
      || !PyArg_ParseTuple(args, "OO!:nvim_create_autocmd", &event, &PyDict_Type, &opts)) {
    return NULL;
  }
  PyObject *options = PyDict_Copy(opts);
  if (options == NULL) {
    return NULL;
  }

  PyObject *callback = NULL;
  PyObject *command = NULL;
  PyObject *pattern = NULL;
  PyObject *desc = NULL;
  PyObject *group = NULL;
  PyObject *buf = NULL;
  PyObject *buffer = NULL;
  PyObject *once = NULL;
  PyObject *nested = NULL;
  static char *keys[] = {
    "callback", "command", "pattern", "desc", "group", "buf", "buffer", "once", "nested", NULL,
  };
  PyObject *empty_args = PyTuple_New(0);
  const char *format = "|OOOOOOOO!O!:nvim_create_autocmd";
  bool parsed = empty_args != NULL
                && PyArg_ParseTupleAndKeywords(empty_args, options, format, keys, &callback,
                                               &command, &pattern, &desc, &group,
                                               &buf, &buffer, &PyBool_Type, &once,
                                               &PyBool_Type, &nested);
  Py_XDECREF(empty_args);

  PyObject *result = NULL;
  PyObject *event_tuple = NULL;
  PyObject *pattern_tuple = NULL;
  PythonNativeAutocmdStrings events = { 0 };
  PythonNativeAutocmdOptions native = { .once = once == Py_True, .nested = nested == Py_True };
  if (!parsed) {
    goto cleanup;
  }
  if ((callback == NULL) == (command == NULL)) {
    PyErr_SetString(PyExc_TypeError, "Specify exactly one of callback or command");
    goto cleanup;
  }
  if (callback != NULL && !PyCallable_Check(callback)) {
    PyErr_SetString(PyExc_TypeError, "Expected an autocommand callable");
    goto cleanup;
  }
  if (buf != NULL && buffer != NULL) {
    PyErr_SetString(PyExc_TypeError, "Specify only one of buf or buffer");
    goto cleanup;
  }
  if (buf == NULL) {
    buf = buffer;
  }
  native.has_buffer = buf != NULL;
  if (!python_native_autocmd_strings(event, &events, &event_tuple)
      || (pattern != NULL
          && !python_native_autocmd_strings(pattern, &native.pattern, &pattern_tuple))
      || (command != NULL && (native.command = python_native_autocmd_string(command)) == NULL)
      || (desc != NULL && (native.desc = python_native_autocmd_string(desc)) == NULL)
      || (buf != NULL && !python_native_autocmd_integer(buf, &native.buffer))) {
    goto cleanup;
  }
  if (group != NULL) {
    if (PyUnicode_Check(group)) {
      native.group_name = python_native_autocmd_string(group);
      if (native.group_name == NULL) {
        goto cleanup;
      }
    } else {
      native.has_group_id = true;
      if (!python_native_autocmd_integer(group, &native.group_id)) {
        goto cleanup;
      }
    }
  }

  int64_t id = python_native_create_autocmd(events, &native, callback, python_native_set_error);
  if (id != 0) {
    result = PyLong_FromLongLong(id);
    if (result == NULL) {
      python_native_del_autocmd(id, python_native_set_error);
    }
  }

cleanup:
  PyMem_Free(events.items);
  PyMem_Free(native.pattern.items);
  Py_XDECREF(event_tuple);
  Py_XDECREF(pattern_tuple);
  Py_DECREF(options);
  return result;
}

static const char lua_payload_error[] = "Python autocommand data cannot contain Lua references";

static PyObject *python_native_decode_string(PythonNativeString string)
{
  if (string.size > (size_t)PY_SSIZE_T_MAX) {
    PyErr_SetString(PyExc_OverflowError, "Autocommand string is too large for Python");
    return NULL;
  }
  return PyUnicode_DecodeUTF8(string.data == NULL ? "" : string.data,
                              (Py_ssize_t)string.size, "surrogateescape");
}

static PyObject *python_native_object(const struct object *object);

static PyObject *python_native_container(const struct object *object, PythonNativeValue value)
{
  size_t size = value.data.size;
  if (size > (size_t)PY_SSIZE_T_MAX) {
    PyErr_SetString(PyExc_OverflowError, "Autocommand container is too large for Python");
    return NULL;
  }
  if (Py_EnterRecursiveCall(" while converting autocommand data") != 0) {
    return NULL;
  }

  bool is_array = value.type == kPythonNativeArray;
  PyObject *container = is_array ? PyList_New((Py_ssize_t)size) : PyDict_New();
  for (size_t i = 0; container != NULL && i < size; i++) {
    if (is_array) {
      PyObject *item = python_native_object(python_native_array_item(object, i));
      if (item == NULL) {
        Py_CLEAR(container);
        break;
      }
      PyList_SET_ITEM(container, (Py_ssize_t)i, item);
    } else {
      PythonNativeString key_bytes;
      const struct object *entry = python_native_dict_item(object, i, &key_bytes);
      PyObject *key = python_native_decode_string(key_bytes);
      PyObject *item = key == NULL ? NULL : python_native_object(entry);
      if (item == NULL || PyDict_SetItem(container, key, item) < 0) {
        Py_CLEAR(container);
      }
      Py_XDECREF(key);
      Py_XDECREF(item);
    }
  }

  Py_LeaveRecursiveCall();
  return container;
}

static PyObject *python_native_object(const struct object *object)
{
  PythonNativeValue value = python_native_read_value(object);
  switch (value.type) {
  case kPythonNativeNil:
    Py_RETURN_NONE;
  case kPythonNativeBoolean:
    return PyBool_FromLong(value.data.boolean);
  case kPythonNativeInteger:
    return PyLong_FromLongLong(value.data.integer);
  case kPythonNativeFloat:
    return PyFloat_FromDouble(value.data.floating);
  case kPythonNativeString:
    return python_native_decode_string(value.data.string);
  case kPythonNativeArray:
  case kPythonNativeDict:
    return python_native_container(object, value);
  case kPythonNativeLuaRef:
    PyErr_SetString(PyExc_TypeError, lua_payload_error);
    return NULL;
  }
  PyErr_SetString(PyExc_RuntimeError, "Unknown autocommand data type");
  return NULL;
}

static PyObject *python_native_autocmd_text(const char *text)
{
  if (text == NULL) {
    text = "";
  }
  return PyUnicode_DecodeUTF8(text, (Py_ssize_t)strlen(text), "surrogateescape");
}

static PyObject *python_native_autocmd_event(const PythonNativeAutocmdEvent *event)
{
  PyObject *match = python_native_autocmd_text(event->match);
  if (match == NULL) {
    return NULL;
  }
  if (event->user_only) {
    return Py_BuildValue("{s:L,s:s,s:N}", "id", (long long)event->id, "event", event->name,
                         "match", match);
  }
  PyObject *file = python_native_autocmd_text(event->file);
  if (file == NULL) {
    Py_DECREF(match);
    return NULL;
  }
  PyObject *dict = Py_BuildValue("{s:L,s:s,s:N,s:N,s:L,s:L}",
                                 "id", (long long)event->id, "event", event->name, "match", match,
                                 "file", file, "buf", (long long)event->buf,
                                 "win", (long long)event->win);
  if (dict != NULL && event->group > 0) {
    PyObject *group = PyLong_FromLong(event->group);
    if (group == NULL || PyDict_SetItemString(dict, "group", group) < 0) {
      Py_CLEAR(dict);
    }
    Py_XDECREF(group);
  }
  if (dict != NULL && event->data != NULL) {
    PyObject *data = python_native_object(event->data);
    if (data == NULL || PyDict_SetItemString(dict, "data", data) < 0) {
      Py_CLEAR(dict);
    }
    Py_XDECREF(data);
  }
  return dict;
}

bool python_native_call_autocmd(void *callback, const PythonNativeAutocmdEvent *event)
{
  PyGILState_STATE gil = PyGILState_Ensure();
  PyObject *callable = (PyObject *)callback;
  Py_INCREF(callable);
  PyObject *dict = python_native_autocmd_event(event);
  if (dict == NULL && PyErr_ExceptionMatches(PyExc_TypeError)) {
    PyErr_Clear();
    python_native_emit(lua_payload_error, true);
    Py_DECREF(callable);
    PyGILState_Release(gil);
    return false;
  }
  PyObject *context = dict == NULL ? NULL
                                   : Py_BuildValue("{s:O,s:N,s:O}", "callback",
                                                   callable, "event", dict,
                                                   "check_return", event->user_only
                                                   ? Py_False : Py_True);
  bool remove = python_native_run(context, python_native_emit);
  Py_DECREF(callable);
  PyGILState_Release(gil);
  return remove;
}

void python_native_call_keymap(void *callback)
{
  PyGILState_STATE gil = PyGILState_Ensure();
  Py_INCREF((PyObject *)callback);
  PyObject *context = Py_BuildValue("{s:N,s:O}", "callback", (PyObject *)callback,
                                   "event", Py_None);
  python_native_run(context, python_native_emit);
  PyGILState_Release(gil);
}

void python_native_retain_callback(void *callback)
{
  Py_INCREF((PyObject *)callback);
}

void python_native_release_callback(void *callback)
{
  PyGILState_STATE gil = PyGILState_Ensure();
  // A finalizer can run during DECREF while the editor is changing its callback list.
  bool was_releasing = releasing_callback;
  releasing_callback = true;
  Py_DECREF((PyObject *)callback);
  releasing_callback = was_releasing;
  PyGILState_Release(gil);
}

static bool python_native_check_keymap_mode(const char *mode)
{
  if (strcmp(mode, "n") == 0) {
    return true;
  }
  PyErr_SetString(PyExc_ValueError, "Python keymaps support normal mode ('n')");
  return false;
}

static PyObject *py_vim_keymap_set(PyObject *self, PyObject *args)
{
  (void)self;
  const char *mode;
  const char *lhs;
  PyObject *callback;
  if (!python_native_check_editor_callback()
      || !PyArg_ParseTuple(args, "ssO:set", &mode, &lhs, &callback)
      || !python_native_check_keymap_mode(mode)) {
    return NULL;
  }
  if (!PyCallable_Check(callback)) {
    PyErr_SetString(PyExc_TypeError, "vim.keymap.set expects a callable");
    return NULL;
  }
  if (!python_native_modify_keymap(lhs, callback, python_native_set_error)) {
    return NULL;
  }
  Py_RETURN_NONE;
}

static PyObject *py_vim_keymap_delete(PyObject *self, PyObject *args)
{
  (void)self;
  const char *mode;
  const char *lhs;
  if (!python_native_check_editor_callback()
      || !PyArg_ParseTuple(args, "ss:delete", &mode, &lhs)
      || !python_native_check_keymap_mode(mode)
      || !python_native_modify_keymap(lhs, NULL, python_native_set_error)) {
    return NULL;
  }
  Py_RETURN_NONE;
}

static PyMethodDef vim_keymap_methods[] = {
  { "set", py_vim_keymap_set, METH_VARARGS, "Register a global normal-mode Python keymap." },
  { "delete", py_vim_keymap_delete, METH_VARARGS, "Delete a global normal-mode keymap." },
  { NULL, NULL, 0, NULL },
};

static PyMethodDef vim_native_methods[] = {
  { "schedule", py_vim_schedule, METH_O, NULL },
  { "create_user_autocmd", py_vim_create_user_autocmd, METH_VARARGS,
    "Register a Python callback for a User event pattern and return its autocommand ID." },
  { "del_autocmd", py_vim_del_autocmd, METH_O, "Delete an autocommand by ID." },
  { "nvim_create_autocmd", py_vim_nvim_create_autocmd, METH_VARARGS,
    "Register an autocommand for one or more events and return its ID." },
  { "nvim_del_autocmd", py_vim_del_autocmd, METH_O, "Delete an autocommand by ID." },
  { NULL, NULL, 0, NULL },
};

static PyObject *PyInit_vim(void)
{
  PyObject *module = PyModule_Create(&vim_module);
  if (module == NULL) {
    return NULL;
  }
  PyObject *keymap = PyModule_New("vim.keymap");
  if (keymap == NULL
      || PyModule_AddFunctions(module, vim_native_methods) < 0
      || PyModule_AddFunctions(keymap, vim_keymap_methods) < 0
      || PyModule_AddObject(module, "keymap", keymap) < 0) {
    Py_XDECREF(keymap);
    Py_DECREF(module);
    return NULL;
  }
  return module;
}

bool python_native_init(void)
{
  if (PyImport_AppendInittab("vim", PyInit_vim) < 0) {
    fprintf(stderr, "Nvim: failed to register the built-in Python module vim\n");
    return false;
  }
  PyConfig config;
  PyConfig_InitIsolatedConfig(&config);
  config.site_import = 0;

  PyStatus status = Py_InitializeFromConfig(&config);
  PyConfig_Clear(&config);
  if (PyStatus_Exception(status)) {
    fprintf(stderr, "Nvim: failed to initialize Python: %s\n",
            status.err_msg == NULL ? "unknown error" : status.err_msg);
    return false;
  }

  if (!python_native_init_queue()) {
    fprintf(stderr, "Nvim: failed to initialize the Python callback queue\n");
    Py_FinalizeEx();
    return false;
  }
  editor_thread = PyThread_get_thread_ident();
  initialized = true;
  editor_state = PyEval_SaveThread();
  return true;
}

void python_native_stop_scheduling(void)
{
  if (initialized) {
    python_native_close_queue();
  }
}

int python_native_finalize(void)
{
  if (!initialized) {
    return 0;
  }

  initialized = false;
  PyEval_RestoreThread(editor_state);
  int status = Py_FinalizeEx();
  python_native_destroy_queue();
  return status;
}

static bool python_native_run(PyObject *context, void (*emit)(const char *, bool))
{
  static const char runner[] =
    "from contextlib import redirect_stdout, redirect_stderr\n"
    "from io import StringIO\n"
    "from traceback import format_exc\n"
    "def message(text):\n"
    "    return text.replace('\\x00', '\\\\x00').encode('utf-8', 'backslashreplace')\n"
    "def run_plugin(code, path):\n"
    "    from os import fsencode\n"
    "    from sys import modules\n"
    "    from types import ModuleType\n"
    "    name = '_nvim_plugin_' + fsencode(path).hex()\n"
    "    module = ModuleType(name)\n"
    "    module.__file__ = path\n"
    "    previous = modules.get(name)\n"
    "    modules[name] = module\n"
    "    try:\n"
    "        exec(code, module.__dict__)\n"
    "    except BaseException:\n"
    "        if previous is None:\n"
    "            modules.pop(name, None)\n"
    "        else:\n"
    "            modules[name] = previous\n"
    "        raise\n"
    "output = StringIO()\n"
    "failure = ''\n"
    "remove = False\n"
    "with redirect_stdout(output), redirect_stderr(output):\n"
    "    try:\n"
    "        if callback is None:\n"
    "            if from_file:\n"
    "                with open(source, 'rb') as config:\n"
    "                    code = compile(config.read(), source, 'exec')\n"
    "                if plugin:\n"
    "                    run_plugin(code, source)\n"
    "                else:\n"
    "                    user_globals['__file__'] = source\n"
    "                    exec(code, user_globals)\n"
    "            else:\n"
    "                exec(compile(source, '<:pynative>', 'exec'), user_globals)\n"
    "        elif event is None:\n"
    "            callback()\n"
    "        elif check_return:\n"
    "            remove = bool(callback(event))\n"
    "        else:\n"
    "            callback(event)\n"
    "    except BaseException:\n"
    "        failure = format_exc()\n"
    "    finally:\n"
    "        callback = None\n"
    "text = message(output.getvalue())\n"
    "error = message(failure)\n";

  PyObject *result = context == NULL ? NULL
                                     : PyRun_StringFlags(runner, Py_file_input, context, context,
                                                         NULL);

  bool ok = false;
  if (result != NULL) {
    PyObject *text = PyDict_GetItemString(context, "text");
    PyObject *error = PyDict_GetItemString(context, "error");
    const char *out = text == NULL ? NULL : PyBytes_AsString(text);
    const char *err = error == NULL ? NULL : PyBytes_AsString(error);
    if (out != NULL && err != NULL) {
      if (*out != '\0') {
        emit(out, false);
      }
      if (*err != '\0') {
        emit(err, true);
      }
      ok = true;
    }
  }

  bool remove = ok && PyDict_GetItemString(context, "remove") == Py_True;
  Py_XDECREF(result);
  Py_XDECREF(context);
  if (!ok) {
    PyErr_Clear();
    emit("Native Python could not run the command", true);
  }
  return remove;
}

typedef enum {
  kPythonInline,
  kPythonConfig,
  kPythonPlugin,
} PythonSourceKind;

static void python_native_exec_code(const char *source, PythonSourceKind kind,
                                    void (*emit)(const char *, bool))
{
  if (!initialized) {
    emit("Native Python is not initialized", true);
    return;
  }

  PyGILState_STATE gil = PyGILState_Ensure();
  PyObject *context = NULL;
  PyObject *main_module = PyImport_AddModule("__main__");
  if (main_module != NULL) {
    bool from_file = kind != kPythonInline;
    PyObject *input = from_file ? PyUnicode_DecodeFSDefault(source) : PyUnicode_FromString(source);
    if (input != NULL) {
      context = Py_BuildValue("{s:N,s:O,s:O,s:O,s:O}", "source", input,
                              "user_globals", PyModule_GetDict(main_module), "callback", Py_None,
                              "from_file", from_file ? Py_True : Py_False,
                              "plugin", kind == kPythonPlugin ? Py_True : Py_False);
    }
  }
  python_native_run(context, emit);
  PyGILState_Release(gil);
}

void python_native_exec(const char *source, void (*emit)(const char *, bool))
{
  python_native_exec_code(source, kPythonInline, emit);
}

void python_native_exec_file(const char *path)
{
  python_native_exec_code(path, kPythonConfig, python_native_emit);
}

void python_native_exec_plugin(const char *path)
{
  python_native_exec_code(path, kPythonPlugin, python_native_emit);
}
