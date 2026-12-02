# Debugging notes

## Three places a value can live

- `lstate` is a local C pointer to a state allocated by LuaJIT. Assigning it to the C global `global_lstate` copies the address.
- Lua’s value stack is how the C API passes values around. An index of `-1` selects the top value, and `-2` selects the next one down.
- Lua’s globals table holds names like `vim`. Setting a table field creates a reference to the value, so the value remains reachable when its stack slot is popped.

For example, the generated API registration ends with `lua_setfield(lstate, -2, "api")` with `[vim, api]` on the stack. Afterward the stack is `[vim]` and `vim.api` references the API table. Later, `lua_setglobal(lstate, "vim")` stores the remaining table under `_G.vim`. [Main initialization](../../src/nvim/lua/executor.c#L923)

## Embedded Lua and callable C functions

`builtin_modules` contains a name, byte pointer, and size for each embedded module. The loader for each name remembers its array index as a closure upvalue. `require()` invokes the loader, which reads the bytecode via `luaL_loadbuffer()` and executes the resulting chunk with `lua_call()`. [Loader](../../src/nvim/lua/executor.c#L782)

Neovim uses LuaJIT’s C API when it calls `lua_pushcfunction()` to register a C wrapper. LuaJIT invokes the wrapper when Lua calls a name like `vim.api.nvim_get_current_line()`. That wrapper calls the Neovim C API for the editor operation, then pushes the result back to Lua. [Editor API implementation](../../src/nvim/api/vim.c#L704)

## `finish` can stop before a C assignment

In the inline `:lua` trace, `finish` returned from `script_get()` to [the assignment in `ex_lua()`](../../src/nvim/lua/executor.c#L1950). The callee had already written the length through `lenp`. The returned pointer was in ARM64 register `x0`, and the next instruction, `str x0, [sp, #0x20]`, still had to store it in `code`. `frame variable code` showed the old stack contents at that stop. Read `x0`, then step over the assignment before inspecting `code`.

## Generated headers and linking

The baseline build uses two LuaJIT artifacts from `.deps`. The standalone executable `.deps/usr/bin/luajit` runs the Lua generator scripts before `build/bin/nvim` is linked. The static library `.deps/usr/lib/libluajit-5.1.a` supplies the Lua runtime inside the finished Neovim executable. The generator commands in `build/build.ninja` invoke `preload_nlua.lua`, which loads the small `nlua0` build helper and then runs the selected generator script.

The declaration generator writes `build/include/api/vim.h.generated.h` with the signature of `nvim_get_current_line()`. The dispatch generator writes full wrapper bodies to headers. `#include` makes those bodies part of the C file being compiled. The Lua wrapper is compiled with [`api_wrappers.c`](../../src/nvim/lua/api_wrappers.c#L17); the RPC wrapper is compiled with [`dispatch.c`](../../src/nvim/api/private/dispatch.c#L7).

In the baseline object files, `nm` shows `T _nvim_get_current_line` in `api/vim.c.o` and `U _nvim_get_current_line` in both wrapper objects. `T` indicates an externally visible code definition and `U` indicates a reference the linker must resolve. The Lua wrapper itself appears as lowercase `t` in `lua/api_wrappers.c.o` because it is `static` and has internal linkage. Linking resolves the C calls. At runtime, the Lua registration code stores the address of the already-linked wrapper in `vim.api`.

## Standalone CPython host

The scratch host included `Python.h`, called `Py_Initialize()` once, ran snippets with `PyRun_SimpleString()`, and called `Py_FinalizeEx()` before returning to the OS. The host checked the execution and finalization status codes.

```sh
clang -Wall -Wextra -g $(python3-config --includes) \
  embed.c $(python3-config --embed --ldflags) -o embed
./embed
otool -L ./embed
```

`--includes` locates the C declarations at compile time. `--embed --ldflags` provides the framework’s link flags. In the verified build, the executable loaded Homebrew’s ARM64 Python framework. The framework’s code was loaded by the time `main()` ran. `Py_IsInitialized()` showed `0` before interpreter initialization, `1` afterward, and `0` again after finalization.

The installed header expanded `PyRun_SimpleString(source)` to `PyRun_SimpleStringFlags(source, NULL)`. ARM64 caller disassembly showed `main()` load the literal address into `x0` and zero into `x1` before calling the framework. The return status came back in `w0` and was then stored in the local C variable.
