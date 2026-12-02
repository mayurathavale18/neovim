#pragma once

#include <stdbool.h>
#include <stdint.h>

struct object;

typedef struct {
  int64_t id;
  const char *name;
  const char *match;
  const char *file;
  int64_t buf;
  int64_t win;
  int group;
  bool user_only;
  const struct object *data;
} PythonNativeAutocmdEvent;

bool python_native_init(void);
void python_native_stop_scheduling(void);
int python_native_finalize(void);
void python_native_exec(const char *source, void (*emit)(const char *, bool));
void python_native_exec_file(const char *path);
void python_native_exec_plugin(const char *path);
bool python_native_call_autocmd(void *callback, const PythonNativeAutocmdEvent *event);
void python_native_call_keymap(void *callback);
void python_native_retain_callback(void *callback);
void python_native_release_callback(void *callback);
