# ADR 0004 · Generate Python API bindings from Neovim API records

**Status** Accepted for the experiment.

## Context

The handwritten getter established how CPython invokes an editor API and takes ownership of a returned string. Neovim's existing dispatch generator already parses annotated API declarations and records the caller-visible types and internal parameters that wrappers must supply.

## Decision

- Feed the existing dispatch records to a Python emitter in the ON build. Select `nvim_get_current_line` and `nvim_set_current_line` explicitly. Validate each signature before writing output. The first two supported shapes are a zero-argument `String` result and a single `String` argument with a `void` result. [Build rule](../../../src/nvim/CMakeLists.txt#L612) · [Signature selection](../../../src/gen/gen_python_api.lua#L103)
- Generate two C headers from those records. Compile the Python wrappers and method table with `runtime.c`. Compile the editor calls and cleanup with `bridge.c`. This keeps Python's headers and Neovim's configuration headers in separate compiler invocations while letting the two files call each other through ordinary C signatures. [Python include](../../../src/nvim/python/runtime.c#L47) · [Bridge include](../../../src/nvim/python/bridge.c#L8)
- Share Python conversion and thread-checking helpers across the generated bindings. Generate the setter's text-lock check from `FUNC_API_TEXTLOCK`. Keep the encoded Python bytes alive through the editor call and translate editor errors into Python exceptions. [Conversion helpers](../../../src/nvim/python/runtime.c#L11) · [Setter emitter](../../../src/gen/gen_python_api.lua#L48)

## Consequences

The two selected APIs use the same editor implementations as the Lua and RPC callers. Expanding the selection requires a supported signature and a reviewed conversion policy. Both scratch builds passed, and the Lua and RPC wrapper headers remained byte-identical. The LLDB trace verified a setter input of four Python code points and five UTF-8 bytes, followed by a Python `None` result and a correct buffer readback. [Checkpoint evidence](../PROGRESS.md)
