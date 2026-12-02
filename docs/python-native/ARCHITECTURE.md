# Neovim Lua integration

These source locations refer to baseline `7f852abacee4829e7082799a60ef99c0b50548dd`. See [PROGRESS.md](PROGRESS.md) for which steps have been observed in LLDB.

## Main-state lifecycle

```text
main → nlua_init
       ├─ luaL_newstate → returns the state pointer
       ├─ luaL_openlibs
       ├─ nlua_state_init
       │  ├─ install print and build vim.api
       │  ├─ lua_setglobal("vim")
       │  └─ nlua_init_packages → require("vim._init_packages")
       │                          → nlua_module_preloader → load and call chunk
       └─ save the pointer in global_lstate and active_lstate

getout → os_exit
         ├─ with EXITFREE: free_all_mem → nlua_free_all_mem
         │                              → nlua_common_free_all_mem → lua_close
         └─ exit
```

1. [`main()`](../../src/nvim/main.c#L299) calls [`nlua_init()`](../../src/nvim/lua/executor.c#L1001) during startup, before sourcing configuration. `luaL_newstate()` allocates the state and `luaL_openlibs()` registers LuaJIT’s standard libraries, including `package` and the global `require`.
2. [`nlua_state_init()`](../../src/nvim/lua/executor.c#L897) installs Neovim’s `print`, creates the `vim` table, and calls the generated `nlua_add_api_functions()` to build and attach `vim.api`. `lua_setglobal(lstate, "vim")` publishes the populated table in Lua’s globals.
3. [`nlua_init_packages()`](../../src/nvim/lua/executor.c#L794) fills `package.preload` and calls `require("vim._init_packages")` under protection. The [registered loader](../../src/nvim/lua/executor.c#L782) loads the module’s embedded bytecode and runs the chunk. The [bootstrap module](../../runtime/lua/vim/_init_packages.lua#L46) sets up runtime-path module search and lazy lookups such as `vim.fs`.
4. After successful initialization, [`nlua_init()`](../../src/nvim/lua/executor.c#L1023) saves the state pointer in `global_lstate` and `active_lstate`. This C pointer assignment happens after the Lua global `vim` is already available.
5. [`getout()`](../../src/nvim/main.c#L894) calls [`os_exit()`](../../src/nvim/main.c#L708). With `EXITFREE`, `os_exit()` calls [`free_all_mem()`](../../src/nvim/memory.c#L1014), which reaches [`nlua_free_all_mem()`](../../src/nvim/lua/executor.c#L1081) and `lua_close()`. The baseline Debug session exited from `:qa!` with `global_lstate` still set and without reaching that call to `lua_close()`.

The embedded Lua modules come from selected runtime `.lua` files. The [CMake rule](../../src/nvim/CMakeLists.txt#L645) runs [`gen_char_blob.lua`](../../src/gen/gen_char_blob.lua#L49), which emits byte arrays and the `builtin_modules` index. In the baseline build, `COMPILE_LUA=ON` enables LuaJIT bytecode generation. The compiler includes those arrays in `nvim` through `build/src/nvim/auto/lua/vim_module.generated.h`.

## Inline Ex execution

```text
do_cmdline → do_one_cmd → execute_cmd0 → ex_lua
                                        ├─ script_get → copies inline source
                                        └─ nlua_exec_typval
                                           ├─ luaL_loadbuffer → pushes chunk
                                           └─ nlua_pcall → chunk → nlua_print
                                                                   → Neovim message
```

[`do_cmdline()`](../../src/nvim/ex_docmd.c#L620) calls `do_one_cmd()`. The latter [points `ea.arg` at the command argument](../../src/nvim/ex_docmd.c#L2255) and calls [`execute_cmd0()`](../../src/nvim/ex_docmd.c#L2364). The command table uses the [`lua` declaration](../../src/nvim/ex_cmds.lua#L1658) to dispatch `CMD_lua` to [`ex_lua()`](../../src/nvim/lua/executor.c#L1936).

For `:lua print("Hello")`, [`script_get()`](../../src/nvim/ex_getln.c#L4516) writes the source length through `&len` and returns an allocated copy. [`ex_lua()`](../../src/nvim/lua/executor.c#L1969) passes the copy to `nlua_exec_typval()` and frees it afterward. [`luaL_loadbuffer()`](../../src/nvim/lua/executor.c#L1652) compiles the text and pushes a callable chunk. [`nlua_pcall()`](../../src/nvim/lua/executor.c#L1661) runs it with zero arguments and requests zero results. LLDB confirmed the caller’s stack change from `[]` to `[chunk]` and back to `[]`. While the chunk ran, [`nlua_print()`](../../src/nvim/lua/executor.c#L1130) saw `"Hello"` in its own call frame and sent it to [Neovim’s message system](../../src/nvim/lua/executor.c#L1115).

A failed load reports `E5107`. A failed protected call reports `E5108` and normally includes a traceback. Both branches pass the error at the top of the stack to [`nlua_error()`](../../src/nvim/lua/executor.c#L306), which displays it and pops it.

## Buffer-range execution

```text
ex_lua → cmd_source_buffer → do_source_ext
                             ├─ do_source_buffer_init → copies the selected lines
                             └─ nlua_exec_ga → joins the lines → nlua_exec_typval
```

When the command has a range and its argument is empty, [`ex_lua()`](../../src/nvim/lua/executor.c#L1940) calls `cmd_source_buffer(eap, true)`. The [buffer sourcing code](../../src/nvim/runtime.c#L2115) copies lines `eap->line1` through `eap->line2` into a growable array. [`do_source_ext()`](../../src/nvim/runtime.c#L2400) hands those lines to [`nlua_exec_ga()`](../../src/nvim/lua/executor.c#L1672), which joins them with newlines and calls the same `nlua_exec_typval()` used for inline Lua. LLDB showed `print(101)` for `:.lua` and `print(101)\nprint(202)` for `:'<,'>lua` as the source strings handed to the executor.

## Lua calling a native editor API

```text
vim.api.nvim_get_current_line()
  → nlua_api_nvim_get_current_line
    → nvim_get_current_line → buffer_get_line → returns C String
    → nlua_push_String → lua_pushlstring → pushes one Lua result
```

The main-state `nlua_add_api_functions()` registers `nlua_api_nvim_get_current_line` under `vim.api.nvim_get_current_line`. The generated wrapper in `build/src/nvim/auto/lua_api_c_bindings.generated.h` checks that the Lua call frame has zero arguments and calls [`nvim_get_current_line()`](../../src/nvim/api/vim.c#L704). Neovim’s C API returns a `String` with a pointer and byte length. In this call, the [buffer API](../../src/nvim/api/buffer.c#L1442) copies the line into the wrapper’s arena, a pool of temporary allocations that can be released together.

The wrapper calls [`nlua_push_String()`](../../src/nvim/lua/converter.c#L653), which passes the bytes and length to `lua_pushlstring()`. LuaJIT pushes a Lua-managed string, so the wrapper can release its arena before returning. The wrapper’s C return value `1` tells LuaJIT to take one result from the stack. LLDB showed a C `String` containing `from the buffer` with length 15 and the Lua stack depth growing from zero to one after conversion.

The generated setter wrapper uses [`nlua_pop_String()`](../../src/nvim/lua/converter.c#L780) in the opposite direction. The converter checks the Lua value’s type, copies the string bytes into the wrapper’s arena, and pops the Lua value. LLDB showed the stack depth dropping from one to zero and `arg1` holding the eight bytes of `from Lua` at the call to [`nvim_set_current_line()`](../../src/nvim/api/vim.c#L714). The getter confirmed the buffer change.

For an argument of the wrong type, the converter pops the input and sets a C validation `Error`. The generated wrapper skips the editor call, releases the arena, formats the error with the parameter name, and raises it with `lua_error()`. LLDB showed `Expected Lua string` in the C error and `Invalid 'line': Expected Lua string` on the Lua stack. Lua’s `pcall()` caught the error, and a subsequent getter returned the original buffer text.

## Build-time API generation

```text
C API definition → gen_declarations.lua → annotated C declaration
  → gen_api_dispatch.lua
    ├─ Lua wrapper + vim.api registration code
    ├─ RPC wrapper + method lookup code
    └─ exported_funcs_metadata.mpack → gen_api_metadata.lua → compiled metadata

Lua: vim.api lookup → Lua wrapper → native C API
RPC: unpack method → look up handler → request_event → RPC wrapper → native C API
```

The C definition of [`nvim_get_current_line()`](../../src/nvim/api/vim.c#L704) carries `FUNC_API_SINCE(1)`. The [declaration-generation rule](../../src/nvim/CMakeLists.txt#L588) creates `build/include/api/vim.h.generated.h` with the annotated declaration. The [dispatch-generation rule](../../src/nvim/CMakeLists.txt#L604) passes the API headers to [`gen_api_dispatch.lua`](../../src/gen/gen_api_dispatch.lua#L183), which parses the declarations and builds function records. The generator records `Arena *` and `Error *` as internal parameters, leaving the getter with zero caller-supplied arguments. [Function record setup](../../src/gen/gen_api_dispatch.lua#L85)

For this getter, the build emits both `nlua_api_nvim_get_current_line` and `handle_nvim_get_current_line`. The Lua wrapper checks and returns values on the Lua stack. The RPC wrapper checks an `Array` of arguments and returns an API `Object`. Both call `nvim_get_current_line()` with an arena and an error pointer. The generator also writes `build/exported_funcs_metadata.mpack`, which a [separate rule](../../src/nvim/CMakeLists.txt#L625) uses to assemble the compiled API metadata.

Decoding the build artifact and querying `vim.fn.api_info().functions` agreed on the getter’s public record. It has zero parameters, return type `String`, `since = 1`, and `method = false`. The [metadata export](../../src/gen/gen_api_dispatch.lua#L298) publishes the callable signature and excludes internal names such as `nvim__*`. The generator retains additional implementation information in its function records, such as whether the native call needs an arena or an error pointer. The [metadata packer](../../src/gen/gen_api_metadata.lua#L53) copies the encoded function list into the `functions` field of the compiled API metadata.

At runtime, Lua resolves `vim.api.nvim_get_current_line` through the API table populated by `nlua_add_api_functions()`. RPC instead receives a method name in a MessagePack request. The [unpacker](../../src/nvim/msgpack_rpc/unpacker.c#L255) calls [`msgpack_rpc_get_handler_for()`](../../src/nvim/api/private/dispatch.c#L11), which uses a generated lookup to select the entry in `method_handlers`. For this non-fast getter, the [channel queues a request event](../../src/nvim/msgpack_rpc/channel.c#L361). [`request_event()`](../../src/nvim/msgpack_rpc/channel.c#L377) calls `handle_nvim_get_current_line` through the function pointer and serializes the result or error into the response. An embedded Neovim child verified that `vim.rpcrequest(chan, "nvim_get_current_line")` returns the text set in the child’s buffer.

## Implications for CPython embedding

The Lua trace informed the first standalone CPython lifetime in Neovim. [ADR 0001](adr/0001-optional-cpython-lifecycle.md) records the implemented build and lifecycle policy. The directions below still apply to command execution and the native bindings.

| Area | What the Lua trace suggests for Python |
| --- | --- |
| Interpreter lifecycle | The editor owns one interpreter in the enabled build. Decide when to register the built-in module and revisit finalization ordering when Python code can call back into the editor during shutdown. |
| Ex commands | Evaluate reuse of Ex parsing and buffer range acquisition. The shared Lua executor shows how inline text and selected buffer lines can feed one interpreter-specific execution path. Preserve the source label for diagnostics. |
| Native bindings | Reuse the editor’s C API operations. Give the Python wrapper responsibility for Python argument conversion, temporary memory, return objects, and translation of Neovim errors into Python exceptions. The setter and getter are small examples for testing both ownership directions. |
| Binding generation | Start with the existing C declaration parser and its richer function records. Those records carry internal parameter and calling information beyond the exported signature. A Python emitter can supply that information while generating Python-specific conversions. |
| Existing callers | Treat Lua and RPC as existing entry points with their own registration and dispatch. A native Python wrapper can call the same editor implementation directly. |

## Native Python Ex execution

The generated command table selects [`ex_pynative()`](../../src/nvim/ex_cmds2.c#L97). It passes inline text straight to [`python_native_exec()`](../../src/nvim/python/runtime.c#L89). For an explicit line range with no inline text, the handler copies the lines from `eap->line1` through `eap->line2`, appends newlines, and passes the combined source to the same executor. Both forms run against the persistent Python `__main__` namespace and send captured output and tracebacks through Neovim's message system. The compiler label for both forms is `<:pynative>`. [Command declaration](../../src/nvim/ex_cmds.lua#L2228) · [Range source assembly](../../src/nvim/ex_cmds2.c#L114)

The provider commands still enter [`ex_python3()`](../../src/nvim/ex_cmds2.c#L81) and `script_host_execute()`. Local LLDB confirmed both command paths in the ON build. For a Visual range spanning lines 2–3, it showed an empty inline argument and one joined source string reaching `python_native_exec()` and printing `42`. [Command and output decisions](adr/0002-native-python-ex-command.md)

## First manual Python binding

Startup registers the `vim` module with `PyImport_AppendInittab()` before initializing CPython. The first `import vim` calls `PyInit_vim()`, whose method table exposes the zero-argument getter. [Module and registration](../../src/nvim/python/runtime.c#L49)

The first binding checked for an initialized runtime on the editor thread. Its editor-side bridge called the native getter with an arena and error pointer. The bridge passed bytes and a length or an error message to the [Python conversion callback](../../src/nvim/python/runtime.c#L16) before releasing those temporary allocations. CPython owns the returned `str`. The callback decodes UTF-8 using `surrogateescape` so undecodable input bytes can round-trip.

LLDB showed five bytes entering the callback for `café`, a non-null Python result before arena cleanup, and Python printing `café 4` afterward. [Binding decisions](adr/0003-manual-python-api-binding.md)

## Generated Python bindings

The [ON build rule](../../src/nvim/CMakeLists.txt#L612) requests both `python_api_bridge.generated.h` and `python_api_bindings.generated.h`. The [Python emitter](../../src/gen/gen_python_api.lua) selects `nvim_get_current_line` and `nvim_set_current_line` from the shared records and checks their signatures before writing output. The bridge header contains the editor calls and cleanup. The bindings header contains the CPython wrappers and method table.

For `String` results, the wrapper uses the existing conversion callback. For a `String` input, the wrapper encodes it into a Python-owned bytes object, keeps that object alive during the editor call, and releases it afterward. The editor handles buffer validation and copying. A successful `void` API call returns Python `None`. The generated setter honors `FUNC_API_TEXTLOCK`. [Conversion helpers](../../src/nvim/python/runtime.c#L11) · [Setter emitter](../../src/gen/gen_python_api.lua#L48)

For `vim.nvim_set_current_line("café")`, LLDB followed `py_nvim_set_current_line` → `python_bridge_nvim_set_current_line` → `nvim_set_current_line`. It showed four Python code points at entry and five UTF-8 bytes at both C stops. The command printed `None` and the getter read back `café`. [Generation design](adr/0004-generated-python-api-bindings.md)

## Python User autocommands

`vim.create_user_autocmd(pattern, fn)` registers one pattern for the existing `User` event and returns an ID from the same allocator used by `nvim_create_autocmd()`. The stored `AutoCmd` owns one Python reference. On a match, Neovim invokes `fn(event)` synchronously on the editor thread and passes a dict with `id`, `event`, and `match`. The Python runner holds its own reference during the call, so the callback can delete its own registration. Callback return values are ignored in this first slice. [Registration bridge](../../src/nvim/python/bridge.c#L91) · [Python invocation](../../src/nvim/python/runtime.c#L158)

Explicit deletion and editor-side clearing use the same release path. On quit, Neovim clears live Python autocommands after event teardown and before finalizing CPython. The OFF build omits Python callback storage and invocation. [Deletion path](../../src/nvim/autocmd.c#L307) · [Shutdown order](../../src/nvim/main.c#L738)

## General Python autocommands

`vim.nvim_create_autocmd(event, opts)` accepts an event name or a list or tuple of names. It accepts a Python callable or an Ex command and uses the editor's existing parser for patterns, groups, and buffer-local registration. The remaining options are `desc`, `once`, and `nested`. The bridge rolls back any entries created under the returned ID if registration fails partway. [Python wrapper](../../src/nvim/python/runtime.c#L220) · [Shared registration](../../src/nvim/api/autocmd.c#L468)

The callback runs synchronously on the editor thread. Its dict has `id`, `event`, `match`, `file`, `buf`, `win`, and `group` for grouped entries. A truthy return removes the fired entry. `vim.nvim_del_autocmd(id)` removes the entries registered under that ID. Each entry owns one reference to the callable, and shutdown clears Python entries across all event types. [Python invocation](../../src/nvim/python/runtime.c#L439) · [Shutdown cleanup](../../src/nvim/autocmd.c#L2487)

When the event supplies `data`, the Python runner copies Neovim API values into Python objects before invoking the callback. Arrays become lists, dictionaries become dicts, nil becomes `None`, and strings use UTF-8 with `surrogateescape` to preserve invalid bytes. An omitted payload leaves the key absent. Lua references are reported as an error for the Python callback. The original User-only wrapper keeps its three-field callback dict. [Bridge value access](../../src/nvim/python/bridge.c#L93) · [Python conversion](../../src/nvim/python/runtime.c#L370)

## Python keymaps

`vim.keymap.set("n", lhs, fn)` registers a global, nonrecursive normal-mode mapping. Neovim resolves key notation and assigns an ID through its existing callable mapping path. Input dispatch looks up the live mapping by ID and invokes the Python callable synchronously on the editor thread. Python callback return values are ignored. [ID lookup](../../src/nvim/mapping.c#L179) · [Input dispatch](../../src/nvim/input.c#L3476)

One strong reference belongs to the mapping and is shared by any alternate key representations. Replacing or removing the mapping releases its reference. The runner holds a separate reference during invocation, so a callback can remove its own mapping. Normal shutdown removes Python mappings before finalizing CPython. `vim.keymap.delete("n", lhs)` deletes by the left-hand side. [Mapping ownership](../../src/nvim/mapping.c#L190) · [Python runner](../../src/nvim/python/runtime.c#L463) · [Shutdown](../../src/nvim/main.c#L743)

## Python startup configuration

The explicit `-u` startup path expands the filename and selects embedded Python for a `.py` suffix. The Python runner reads the file as bytes, compiles it with its absolute filename, and sets `__file__` in the persistent `__main__` namespace used by `:pynative`. CPython handles source encoding declarations. The runner sends output and tracebacks through the same message path as inline Python. This entry point runs after `--cmd` and before plugins. [Startup selection](../../src/nvim/main.c#L2316) · [File execution](../../src/nvim/python/runtime.c#L710)

Normal ON startup tries `init.py` after `init.lua` and `init.vim` within each config directory. The user config directory is searched before the entries in `XDG_CONFIG_DIRS`. An automatically selected Python config uses the existing `MYVIMRC` setter. A Python exception reports the selected file and allows startup to proceed. [Discovery](../../src/nvim/main.c#L2176) · [Startup decision](adr/0006-python-startup-config.md)

## Python runtime plugins

Startup loads the ordinary runtime directories, start packages, then the `after` runtime directories. For each plugin directory, the loader sources `.vim`, `.lua`, and then `.py` files in the ON build, using the existing recursive glob. Optional packages use the same plugin loader on `:packadd`. Each Python plugin runs in its own module with `__file__` set, so its callbacks use the plugin's globals. Neovim's source hooks and script tracking apply. [Loader](../../src/nvim/runtime.c#L1413) · [Plugin decision](adr/0007-python-runtime-plugins.md)
