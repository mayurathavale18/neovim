# ADR 0007 · Load Python files in the existing plugin passes

**Status** Accepted for the experiment.

## Decision

Include `.py` files in the existing recursive plugin scan when native Python is enabled. Within a runtime or package directory, run Python files after Vimscript and Lua. Use the existing source machinery for filename handling, script tracking, and source autocommands. Package loading and the `after` pass use the same plugin callback. [Plugin scan](../../../src/nvim/runtime.c#L408) · [Startup passes](../../../src/nvim/runtime.c#L1413)

Use a separate Python module for each plugin path. This keeps names used by plugin callbacks local to that file and preserves the startup config's globals. The module is registered in `sys.modules` while the file runs and kept on success. Python reports failures through Neovim's message system and the loader continues with later files. [Python entry point](../../../src/nvim/python/runtime.c#L743)
