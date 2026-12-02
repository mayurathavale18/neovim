# ADR 0003 · First manual Python API binding

**Status** Accepted for the experiment.

## Context

The embedded interpreter can execute code through `:pynative`. The first binding needs to verify the reverse call into the editor and establish how Python results outlive Neovim's temporary allocations. Combining `Python.h` with Neovim's memory header in one translation unit produced conflicting configuration macros in the local build.

## Decision

- Register a built-in module named `vim` before CPython initialization. The first method is `vim.nvim_get_current_line()`. CPython enforces its zero-argument signature through `METH_NOARGS`. The spelling is provisional while the public API layout develops. [Module definition](../../../src/nvim/python/runtime.c#L49) · [Module registration](../../../src/nvim/python/runtime.c#L61)
- Keep CPython types and conversions in `runtime.c`. The editor-side `bridge.c` calls the existing getter and hands its bytes and length or its error message to a synchronous callback before clearing the error and freeing the arena. The shared header contains ordinary C types. [Python conversion](../../../src/nvim/python/runtime.c#L16) · [Editor bridge](../../../src/nvim/python/bridge.c#L8)
- Return a Python-owned string decoded from an explicit UTF-8 byte count. Use `surrogateescape` so undecodable bytes can round-trip. Report editor errors as Python exceptions. Calls require an initialized runtime on the editor thread. [Thread check](../../../src/nvim/python/runtime.c#L29)

## Consequences

The method reads current editor state and returns a snapshot that remains valid when the cursor moves or the arena is released. On the local LLDB trace, `café` arrived as five bytes and printed as four Python characters after cleanup. CPython owns the returned object. The manual wrapper provides a reference for the generated bindings in Checkpoint 06.
