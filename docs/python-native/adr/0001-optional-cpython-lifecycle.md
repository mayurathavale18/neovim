# ADR 0001 · Optional CPython lifecycle

**Status** Accepted for the experiment.

## Context

The standalone C host verified initialization, execution in a persistent interpreter, recovery after a Python exception, and finalization. Neovim starts a terminal UI client separately from the editor process and has early exits for informational commands. The editor also has a distinct phase for exit autocommands and event teardown.

## Decision

- Add `ENABLE_PYTHON_NATIVE`, defaulting to `OFF`. The enabled build requires Python 3.8 or newer for `PyConfig` and links `Python3::Python` privately to `nvim_bin`. Keep `Python.h` in the runtime translation unit so its `HAVE_*` macros do not collide with Neovim's build configuration. [Build rules](../../../src/nvim/CMakeLists.txt#L58) · [Runtime file](../../../src/nvim/python/runtime.c#L1)
- Initialize once in the editor process before `--cmd` and user configuration. Start with CPython's isolated configuration and skip `site` startup. This keeps initialization independent of Python environment variables and leaves process signal handling and C standard streams under Neovim's control. [Startup hook](../../../src/nvim/main.c#L478) · [CPython configuration](../../../src/nvim/python/runtime.c#L61)
- Finalize after the editor's exit autocommands and event teardown if initialization succeeded. Keep the call outside `EXITFREE`. A finalization error makes an otherwise successful exit fail and preserves an existing error status. [Shutdown hook](../../../src/nvim/main.c#L734) · [Finalization guard](../../../src/nvim/python/runtime.c#L84)

## Consequences

An OFF build keeps its existing dependency set. An ON build links CPython, and informational invocations such as `--version` skip interpreter initialization. The initial lifecycle stops at an initialized interpreter. Command execution, site-package policy, and callbacks are future work. Revisit finalization ordering when Python code can schedule work or call back into the editor during shutdown.

Both modes rebuilt and passed a headless Lua smoke test. The ON lifecycle was verified with a temporary runtime trace and local LLDB. [Checkpoint evidence](../PROGRESS.md#checkpoint-03--optional-cpython-integration)
