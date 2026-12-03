# Native Python runtime progress

## Baseline

- Branch `feat/python-native`, commit `7f852abacee4829e7082799a60ef99c0b50548dd`.
- `build/bin/nvim` is an Apple Silicon ARM64 Debug build made with Ninja and linked statically with LuaJIT.
- The initial local remote check found the fork configured as `origin` and no `upstream` remote.

## Checkpoint 01

**Path A is complete for the main state.** LLDB showed `main()` calling `nlua_init()`, a non-null local state pointer before the C global was assigned, and equal pointers after the assignment. Attaching `vim.api` produced Lua stack depths `0 → 1 → 2 → 2 → 1`. Stepping into the assignment of the Lua global `vim` exposed LuaJIT’s inlined index helper with `LUA_GLOBALSINDEX` (`-10002`). The package preload and bootstrap path was traced in source. On `:qa!`, LLDB hit `os_exit()` with `getout()` in the backtrace and a non-null `global_lstate`, then exited without hitting `lua_close()`.

**Path B is complete.** LLDB showed `ex_lua()` receiving `CMD_lua`, a zero address count, and inline Lua source in `eap->arg`. In that run, `script_get()` returned a pointer to a copy of `print("Hello")` and wrote `len = 14`. `finish` stopped before the caller’s ARM64 store into `code`. The debugger output and disassembly for that stop are explained in [LEARNING.md](LEARNING.md).

Stepping over `luaL_loadbuffer()` increased the Lua value stack depth from `0` to `1`. `lua_type(lstate, -1)` returned `6` (`LUA_TFUNCTION`), confirming that the compiled chunk is on top of the stack before Lua executes it.

The successful run reached `nlua_print()` through the protected call. Its first Lua argument was `"Hello"`. The command emitted `Hello`, and the stack depth was back at `0` after `nlua_pcall()` returned. LLDB also showed the error value at stack index `-1` in the `E5107` syntax error branch and the `E5108` runtime error branch. A headless run reproduced both messages and the runtime traceback.

In `nlua_exec_ga()`, LLDB showed one buffer line for `:.lua` and both lines joined by a newline for `:'<,'>lua`. Both forms use the same Lua executor as the inline command.

**Path C is complete.** LLDB traced the generated zero-argument wrapper into [`nvim_get_current_line()`](../../src/nvim/api/vim.c#L704), then back to the wrapper. The C return value had 15 bytes of text, `from the buffer`. After `nlua_push_String()` the Lua stack held one string with the same content.

The setter trace showed one Lua string argument at entry and an empty Lua stack after conversion. The generated wrapper passed the eight bytes of `from Lua` as a C `String`, and the getter confirmed the change.

The wrong-type setter call showed the C validation error and the formatted Lua error at the corresponding LLDB breakpoints. Lua’s `pcall()` caught the error, and the buffer retained `original`.

**Path D is complete.** Traced the getter’s annotated C declaration to its generated Lua and RPC wrappers. Decoded the getter’s record from `build/exported_funcs_metadata.mpack` and checked it against `vim.fn.api_info().functions`. Both give zero caller-supplied arguments, a `String` result, and API level 1. Traced RPC method lookup, request scheduling, and response serialization in source. Verified the RPC path by requesting the current line from a separate `nvim --embed` process over standard input and output.

**Checkpoint 01 is complete.** The [architecture notes](ARCHITECTURE.md) contain the source-linked call graphs and the implications for CPython embedding. The [roadmap](ROADMAP.md) records the satisfied completion criteria.

## Checkpoint 02 · Standalone CPython embedding

**Complete.** The local Homebrew CPython is ARM64 and reported version `3.15.2`. A scratch C program built with Apple Clang called `Py_Initialize()`, ran `print(6 * 7)` with `PyRun_SimpleString()`, and shut down with `Py_FinalizeEx()`. It printed `42` and exited successfully. `otool -L` confirmed a dependency on the Homebrew Python framework. The scratch program and build command are described in [LEARNING.md](LEARNING.md#standalone-cpython-host).

The learner reproduced the output `42` and verified the call from host `main` to `Py_Initialize()` in LLDB. `Py_IsInitialized()` changes from `0` to `1` across that call. In this CPython build, `PyRun_SimpleString(s)` expands to `PyRun_SimpleStringFlags((s), NULL)`. The host's undefined symbol list confirmed it references `PyRun_SimpleStringFlags`, and LLDB resolved its entry in the Python framework.

The execution trace verified the source pointer in `x0` and zero in `x1` at `PyRun_SimpleStringFlags` entry. The Python code printed `42`. Stepping over the host's store after returning showed `run_status = 0`. Host disassembly confirmed that `main` sets the argument registers after `Py_Initialize()` returns and immediately before calling `PyRun_SimpleStringFlags`.

The shutdown trace confirmed that `Py_FinalizeEx()` returned `0` and that `Py_IsInitialized()` changed from `1` to `0`. The host was still able to run C code after finalization.

Two separate calls to `PyRun_SimpleString()` shared globals in the same interpreter. The first set `counter = 40`, and the second incremented it and printed `42`. This behavior was reproduced locally by the learner.

The error exercise verified that `raise ValueError('from Python')` printed a traceback to stderr and returned `-1`. The next call ran successfully in the same interpreter and returned `0`. An editor integration that needs to format and display Python exceptions itself should evaluate an execution API that exposes the exception to C.

## Checkpoint 03 · Optional CPython integration

**Complete.** The baseline Neovim checkout declares a CMake 3.16 minimum. Its `nvim_bin` target produces the editor executable. A separate CMake 4.5.1 and Ninja probe verified `ENABLE_PYTHON_NATIVE` with two fresh build directories. The disabled build skipped Python discovery and had no Python library dependency. The enabled build found ARM64 Homebrew CPython `3.15.2` with the `Development` component of `FindPython3`, linked to `Python3::Python`, and ran the standalone snippet successfully. The `Development` component preserves the declared CMake minimum. The narrower `Development.Embed` component was added in CMake 3.18.

The default-off option is in [`src/nvim/CMakeLists.txt`](../../src/nvim/CMakeLists.txt#L58). Fresh Neovim Debug builds of `nvim_bin` passed in both modes. The ON build defined `HAVE_PYTHON_NATIVE` and linked the Homebrew Python framework. The OFF build had neither the definition nor a Python library dependency. Both ran a headless Lua smoke test. The original `build/bin/nvim` retained its SHA-256, size, inode, and modification time.

The builds reused `.deps/usr` through `CMAKE_PREFIX_PATH` and used separate `cmake -B` directories under `/tmp`. The first compile hit a permissions error in the shared `ccache` directory. Retrying both builds with `CCACHE_DISABLE=1` succeeded.

The guarded lifecycle hooks now call [`python_native_init()`](../../src/nvim/python/runtime.c#L61) before `--cmd` and [`python_native_finalize()`](../../src/nvim/python/runtime.c#L84) after event teardown. The finalization call is outside the teardown failure branch so successful exits run it too. `Python.h` stays in `runtime.c` to avoid conflicts with Neovim's configuration macros. The enabled CMake build requires Python 3.8 or newer for `PyConfig`.

Both scratch variants rebuilt successfully and passed `--version` and headless Lua smoke tests. A temporary runtime trace of the ON binary verified initialization `0 → 1` before `--cmd`, followed by `VimLeave` and finalization `1 → 0` with status `0`. The `--version`, `--help`, and `--api-info` paths made neither lifecycle call. The OFF binary had no Python library or lifecycle imports. The original `build/bin/nvim` fingerprint matched the previous check.

Local LLDB independently verified initialization and finalization in the ON build and the absence of both CPython calls on `--version`. The build and lifecycle decisions are recorded in [ADR 0001](adr/0001-optional-cpython-lifecycle.md).

## Checkpoint 04 · Native Python command execution

**Complete.** The existing inline commands `:python`, `:py3`, `:python3`, `:pyx`, and `:pythonx` all select [`ex_python3()`](../../src/nvim/ex_cmds2.c#L81). It calls `script_host_execute()`, which gets the source via `script_get()`, adds the range endpoints, and calls the provider. [`provider#python3#Call`](../../runtime/autoload/provider/python3.vim#L5) delegates to Lua, where the [provider sends `python_execute` over RPC](../../runtime/lua/vim/provider/python.lua#L150) to a separate Python host.

Local LLDB confirmed that `:python3` reaches `script_host_execute()`. A separate source copy tested a new `:pynative` entry after the existing Python entries. The enabled build ran inline code in the persistent `__main__` namespace, routed captured Python output to Neovim's message system, and reported exceptions without ending the host. An embedded RPC session still accepted requests after native Python printed. The disabled build returned an explicit message, and both variants preserved the provider command names and dispatched `:python3` to a test provider.

The checkout now contains the command entry, [`ex_pynative()`](../../src/nvim/ex_cmds2.c#L97), and [`python_native_exec()`](../../src/nvim/python/runtime.c#L94). Rebuilt the ON and OFF variants from the checkout and repeated the persistence, output, exception, Lua, and RPC checks successfully. The OFF build reported that native Python was disabled and had no Python framework dependency. In both variants `:python3` passed the original source to a test provider and existing command abbreviations resolved as before. The Homebrew interpreter used for the experiment did not have `pynvim` installed.

Local LLDB verified all five stops. Inline `:pynative` reached `ex_pynative`, `python_native_exec`, and `pynative_emit`. Inline `:python3` reached `ex_python3` and `script_host_execute` with provider name `python3`.

The range form now accepts `:.pynative` and `:'<,'>pynative`. The [Ex handler](../../src/nvim/ex_cmds2.c#L114) copies the selected lines with indentation and blank lines intact, then passes the combined source to the existing executor. As with `:lua`, inline text takes precedence when supplied. Local LLDB showed `line1 = 2`, `line2 = 3`, and an empty `eap->arg`. The joined source from those lines printed `42`. Headless checks verified both range forms, shared globals across inline and ranged calls, the missing argument error, NUL rejection, OFF behavior, and legacy command lookup. Both variants rebuilt, and the original `build/bin/nvim` fingerprint matched. The command and output policy is recorded in [ADR 0002](adr/0002-native-python-ex-command.md).

## Checkpoint 05 · Manual native API binding

**Complete.** The learner verified that `import vim` reports `built-in` and that the first method returned `mock line`. The getter now calls [`nvim_get_current_line()`](../../src/nvim/api/vim.c#L704) through a small editor-side bridge. The ON build returned `first line` and `café` as the cursor moved, and a saved Python string survived later editor calls.

Local LLDB showed `size = 5` at the conversion callback for `café` and a non-null `PyObject *result` before the bridge freed the arena. Python then printed `café 4`, confirming the string survived cleanup and that its four code points occupied five UTF-8 bytes. The binding and ownership decisions are recorded in [ADR 0003](adr/0003-manual-python-api-binding.md).

## Checkpoint 06 · Generated native bindings

**Complete.** The first generator change produced the editor-side current-line getter from its API record. The next change moved Python-specific generation into [`gen_python_api.lua`](../../src/gen/gen_python_api.lua). It selects the getter and setter from the shared API records and emits their editor bridges, Python wrappers, and method table. The getter uses `METH_NOARGS` and returns a `str`. The setter uses `METH_O`, accepts one `str`, and returns `None`. Both use the shared conversion, thread check, and error helpers. The setter's generated bridge applies the `FUNC_API_TEXTLOCK` annotation.

Both scratch builds passed. Lua and RPC wrapper headers remained byte-identical. In the ON build, the setter returned `None` and the getter read back `café`. Embedded NUL and invalid UTF-8 bytes round-tripped. Wrong argument counts, wrong types, newlines, and a non-modifiable buffer produced Python errors. The OFF build generated neither Python header and retained its disabled-command behavior. The original `build/bin/nvim` fingerprint matched.

Local LLDB verified all three setter stops. `py_nvim_set_current_line` saw a Python `str` with four code points. `python_bridge_nvim_set_current_line` received five UTF-8 bytes, and `nvim_set_current_line` saw a C `String` with the same byte count. Continuing printed `None` followed by the getter reading back `café`. [Generation design](adr/0004-generated-python-api-bindings.md)

## Checkpoint 07 · Callbacks, threading, and the event loop

**Complete.** The built-in Python `vim.schedule(fn)` accepts a callable from the editor thread or a worker in the main Python interpreter. The event owns a strong reference until the Python runner takes over. The runner uses the same output and traceback handling as `:pynative`. The first implementation verified editor-thread deferral and callback lifetime using `weakref`. [Python wrapper](../../src/nvim/python/runtime.c#L78)

The ON scratch build verified that a worker can submit a callback, the callback runs on the original editor thread and updates the buffer, and the worker's direct getter call raises `RuntimeError`. A test with 20 workers verified that all callbacks ran and that their weak references cleared afterward. Normal quit ran a pending worker callback and rejected a submission from `VimLeave`. The OFF build ran Lua and reported that native Python was disabled. The original `build/bin/nvim` fingerprint matched. [Scheduling decision](adr/0005-python-callback-scheduling.md)

Local LLDB verified the Lua autocommand lifecycle. Registration copied a Lua registry reference into the stored `AutoCmd`. Both matching `User` events used that stored reference and passed one event table. Deleting the registration reached `callback_free()` and cleared the reference. A third event ran no callback, and the weak reference cleared after collection. [Registration](../../src/nvim/autocmd.c#L1123) · [Invocation](../../src/nvim/autocmd.c#L1993) · [Release](../../src/nvim/eval/typval.c#L1893)

The first Python autocommand supports `vim.create_user_autocmd(pattern, fn)` and explicit deletion through `vim.del_autocmd(id)`. The ON build verified editor-thread invocation, pattern matching, event fields, callback lifetime across two events, self-deletion, removal via Lua, and release before Python `atexit`. Callback exceptions used the editor's message path. The worker scheduling probe and the Lua autocommand lifecycle still passed. The OFF build rebuilt and passed the Lua lifecycle probe. [Python wrapper](../../src/nvim/python/runtime.c#L118)

The ON build now supports `vim.nvim_create_autocmd(event, opts)` and `vim.nvim_del_autocmd(id)`. Headless checks covered registration across multiple events and patterns, named and numeric groups, a buffer-local `BufEnter`, descriptions, Ex commands, nested dispatch, one-shot callbacks, truthy returns, rollback on invalid events, and clearing references for a non-`User` event before `atexit`. The original Python User probe and OFF Lua probe passed again. [General autocommand architecture](ARCHITECTURE.md#general-python-autocommands)

General Python autocommands now expose `ev["data"]` when the emitter supplies a payload. Headless Lua and RPC probes verified nested conversion, nil, and Unicode. The Lua probe also covered missing data, embedded NUL, invalid UTF-8 in strings and keys, retained Python data after the event, and rejection of Lua function references. [Payload conversion](../../src/nvim/python/runtime.c#L370)

The ON scratch build verified a global normal-mode `vim.keymap.set("n", "<leader>h", fn)` mapping. The same callable ran twice on the editor thread. Replacement, `vim.keymap.delete()`, `:nunmap`, and `:nmapclear` released the mapping's reference, including a mapping that deleted itself and a `<C-H>` mapping with alternate key encodings. A shutdown probe confirmed release before Python `atexit`. Lua callback mappings worked in both scratch builds. Worker scheduling and autocommand payloads still passed their ON probes. [Keymap dispatch](../../src/nvim/input.c#L3476)

## Checkpoint 08 · Python configuration and plugins

**Complete.** The first slice supports explicit `-u /path/to/init.py`. The ON scratch build verified environment-variable and relative paths, `__file__`, a Latin-1 encoding declaration, and execution between `--cmd` and plugin loading. A Python keymap registered by the config worked after startup. Missing files, syntax errors, and runtime errors identified the file and startup continued. Both scratch builds still load explicit Lua and Vimscript configs. The OFF build reports that native Python is disabled for a Python config. [Startup selection](../../src/nvim/main.c#L2316)

Automatic discovery now checks for `init.py` in native Python builds. An isolated `NVIM_APPNAME` probe verified config-home and fallback-directory precedence, `MYVIMRC`, plugin loading after Python configuration, bypass via `VIMINIT`, explicit `-u`, `-u NONE`, `-u NORC`, and `--clean`. The probe checked the existing Lua/Vimscript conflict diagnostic and showed that OFF startup skips the Python candidates. [Discovery policy](adr/0006-python-startup-config.md)

The ON build verified `plugin/**/*.py` in ordinary runtime directories, start packages, `after/plugin/`, and optional packages loaded by `:packadd`. Traces showed Vimscript, Lua, then Python within each directory. Probes also verified sourcing hooks and script tracking, separate plugin globals and config globals, error isolation, and startup suppression via `--noplugin` and `noloadplugins`. The OFF build retained Vimscript and Lua plugin loading. [Plugin loading decision](adr/0007-python-runtime-plugins.md)

## Checkpoint 09 · Regression tests, benchmarks, sanitizers, and CI

**Complete.** The functional harness now reads the configured Python build mode. The native Python spec covers command execution and errors, the generated line bindings, provider routing, startup and plugin loading, worker scheduling, and autocommand payload and reference handling. The ON build passed five cases and the OFF build passed three. The existing user-config startup group passed all 13 cases in each build. [Functional spec](../../test/functional/core/python_native_spec.lua)

Run the focused spec with either scratch build directory in `scratch_build`.

```sh
TEST_FILE=test/functional/core/python_native_spec.lua CCACHE_DISABLE=1 \
  cmake --build "$scratch_build" --target functionaltest
```

The first benchmark compares the steady-state `nvim_get_current_line()` call through embedded Python and the synchronous `:python3` provider. Both paths used CPython 3.15.2 and the same ARM64 macOS Release build. The provider used pynvim 0.6.0 with msgpack 1.2.4 and greenlet 3.5.6 in a temporary virtual environment. The script warmed each getter with 1,000 calls, then alternated nine samples of 10,000 calls per path. Five fresh Neovim processes gave native medians of 0.058–0.060 µs/call and RPC medians of 10.292–10.594 µs/call, a 172–180× latency ratio. The timer covers the Python loop and API calls for this short line, and excludes startup, provider launch, and results reporting. [Benchmark script](benchmarks/current_line.py)

```sh
python3 docs/python-native/benchmarks/current_line.py \
  "$release_build/bin/nvim" "$provider_venv/bin/python"
```

Fresh Apple Clang Debug builds with `ENABLE_ASAN_UBSAN=ON` passed the native Python functional spec. The ON build passed five cases and the OFF build passed three with no ASan or UBSan diagnostics. An additional ON probe verified that normal shutdown ran a worker callback queued before quit and rejected new submissions from `VimLeave`. Apple Clang's sanitizer runtime on this ARM64 macOS host rejected leak detection, so the runs used `ASAN_OPTIONS=detect_leaks=0:halt_on_error=1` and `UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1`. The separately installed CPython library and reused native dependencies were outside the instrumented build.

The Native Python GitHub Actions workflow builds an Ubuntu ASan/UBSan matrix with native Python ON and OFF. Both jobs run the focused functional spec with `detect_leaks=1` and check for reports left after teardown. The workflow passed actionlint, the local macOS regression rerun passed in both modes, and the first hosted Linux run passed both jobs. Checkpoint 10 is the public design proposal and contributor onboarding. [CI workflow](../../.github/workflows/python-native.yml) · [First passing Linux run](https://github.com/mayurathavale18/nvim-python-native/actions/runs/46817131867)

## Checkpoint 10 · Public design proposal and contributor onboarding

**Complete.** The maintainer-facing design proposal describes the prototype, gives the benchmark methodology and CI evidence, and asks whether upstream would consider a smaller default-OFF slice. The contributor guide covers isolated ON and OFF builds, the focused regression spec, and starter tasks. Fresh macOS scratch builds using the existing bundled dependencies passed the documented smoke checks and regression spec. [Design proposal](DESIGN_PROPOSAL.md) · [Contributor guide](CONTRIBUTING.md)
