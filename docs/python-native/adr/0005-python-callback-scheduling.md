# ADR 0005 · Schedule Python callbacks on the editor thread

**Status** Accepted for the experiment.

## Decision

- Run native Python buffer APIs and scheduled callbacks on the editor thread. Accept `vim.schedule(fn)` from workers in the main interpreter. Detach the editor's Python thread state when it returns to Neovim, attach on entry to Python, and restore the saved state before finalizing. [Python entry points](../../../src/nvim/python/runtime.c#L68)
- Queue editor submissions directly on `main_loop.events`. Store worker submissions in a mutex-protected queue. Use Neovim's fast event path to wake the editor and forward those submissions to its normal queue. The pending event owns a Python reference until execution. [Queue bridge](../../../src/nvim/python/bridge.c#L33)
- Close submission before `VimLeave`, with a second hook for paths that enter `os_exit()` directly. Closing moves accepted worker events into `main_loop.events` under the same mutex used for submission. This lets the existing teardown drain run the callbacks before CPython finalizes. [Queue close](../../../src/nvim/python/bridge.c#L41) · [Teardown order](../../../src/nvim/main.c#L178)

## Consequences

Worker submissions preserve their order in the worker queue. Editor submissions can enter the editor queue before a pending worker batch is forwarded, so callers should use explicit coordination for ordering across threads. Callbacks share the `:pynative` output and traceback handler. Python code running independently on a worker can write to the process streams outside that capture.
