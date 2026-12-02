# ADR 0002 · Native Python Ex command

**Status** Accepted for the experiment.

## Context

Neovim already routes `:python3` and related commands through a separate provider. The embedded interpreter needs an explicit entry point for running inline code and selected buffer lines. Native Python messages also need to go through Neovim so they can be displayed in the editor and captured by API callers.

## Decision

- Add `:pynative` after the existing Python entries in the Ex command table to preserve existing abbreviations. The OFF build recognizes the command and reports that native Python is disabled. [Command declaration](../../../src/nvim/ex_cmds.lua#L2228) · [Ex handler](../../../src/nvim/ex_cmds2.c#L97)
- Use the same source selection rule as `:lua`. Execute inline text when supplied. For an explicit line range with an empty argument, copy those buffer lines and preserve their order, indentation, and blank lines. Send either source string to the same execution function. [Range handling](../../../src/nvim/ex_cmds2.c#L105)
- Execute in the persistent Python `__main__` namespace. Capture Python's `sys.stdout` and `sys.stderr` during the command, and send the captured text and exception tracebacks through Neovim's message system. Report `SystemExit` as a command error. [Execution helper](../../../src/nvim/python/runtime.c#L94) · [Message callback](../../../src/nvim/ex_cmds2.c#L87)

## Consequences

Inline commands and selected ranges share variables within one Neovim process. Diagnostics use `<:pynative>` and compiler line numbers relative to the supplied source string. Output capture covers Python's redirected streams. Writes made directly to OS file descriptors are outside that capture.

The ON and OFF builds, legacy provider dispatch, and the embedded RPC session were checked separately. Local LLDB verified both the inline handoff and the range handoff. [Checkpoint evidence](../PROGRESS.md)
