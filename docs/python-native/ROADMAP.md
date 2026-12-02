# Native Python runtime roadmap

The project aims to embed CPython as an optional runtime alongside LuaJIT and the existing RPC Python provider. The development branch is `feat/python-native`. The experimental binary is `build/bin/nvim`.

- [x] 00 — Set up the development environment and Debug build.
- [x] 01 — Reverse-engineer Neovim’s Lua integration.
- [x] 02 — Run a standalone CPython embedding experiment in C.
- [x] 03 — Integrate an optional CPython runtime into Neovim.
- [x] 04 — Execute Python from Neovim commands.
- [x] 05 — Implement manual native API bindings.
- [x] 06 — Generate native API bindings.
- [x] 07 — Integrate callbacks, threading, and the event loop.
- [x] 08 — Support Python configuration and plugins.
- [x] 09 — Add benchmarks, sanitizers, regression tests, and CI.
- [x] 10 — Prepare a public design proposal and contributor onboarding.

## Checkpoint 01 completion criteria

- [x] Trace the main Lua state from startup to process exit and identify the explicit cleanup path.
- [x] Trace inline `:lua` in LLDB through Ex dispatch, source extraction, compilation, protected execution, output, and errors.
- [x] Trace how `:.lua` and `:'<,'>lua` turn buffer lines into Lua source.
- [x] Inspect the Lua value stack across compilation and execution.
- [x] Trace a Lua call into a generated wrapper and through to a native editor API.
- [x] Trace build-time API metadata and compare Lua and RPC dispatch.
- [x] Finish the source-linked call graphs and record implications for CPython embedding.

Resume from [PROGRESS.md](PROGRESS.md).
