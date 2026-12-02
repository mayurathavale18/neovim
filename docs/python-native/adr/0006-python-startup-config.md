# ADR 0006 · Load Python startup configuration in the user config phase

**Status** Accepted for the experiment.

## Decision

Use the explicit `-u` file selection and the existing automatic discovery sequence. With native Python enabled, try `init.py` after `init.lua` and `init.vim` in each config directory. Preserve the priority of the user config directory over `XDG_CONFIG_DIRS` and the priority of `VIMINIT` over automatic discovery. Use the existing `MYVIMRC` setter for the automatically selected config. [Discovery](../../../src/nvim/main.c#L2176)

Reuse the embedded runner and its persistent globals, output capture, and traceback handling. Pass source bytes to CPython with the absolute filename. A readable Python config is the selected config even if compilation or execution raises, so startup continues without selecting a second config after partial execution. The OFF build skips automatic Python candidates and reports that native Python is disabled for an explicit Python file. [Execution](../../../src/nvim/python/runtime.c#L710)
