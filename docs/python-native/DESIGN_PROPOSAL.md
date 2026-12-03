# Optional embedded CPython for Neovim

**Status** · Historical upstream proposal. Neovim maintainers cited simplifying the core as a project direction. Development continues independently on the fork’s default branch. [Current fork](https://github.com/mayurathavale18/nvim-python-native) · [Prototype revision](https://github.com/mayurathavale18/nvim-python-native/tree/01f13282db7cf53483411ad84f54f752397297d5)

## Summary

This proposal adds CPython as an optional in-process scripting runtime. The CMake option `ENABLE_PYTHON_NATIVE` defaults to OFF, so builders choose whether to link Python. The embedded interpreter exposes selected Neovim APIs through a built-in `vim` module. LuaJIT and the existing MessagePack RPC Python provider remain available. In particular, `:python3` keeps routing to the provider, and `:pynative` is the prototype's explicit entry point for embedded Python. [Build and lifecycle decision](https://github.com/mayurathavale18/nvim-python-native/blob/01f13282db7cf53483411ad84f54f752397297d5/docs/python-native/adr/0001-optional-cpython-lifecycle.md) · [Command decision](https://github.com/mayurathavale18/nvim-python-native/blob/01f13282db7cf53483411ad84f54f752397297d5/docs/python-native/adr/0002-native-python-ex-command.md)

The use case is Python configuration or a plugin that frequently reads or changes editor state in a synchronous callback. An embedded call can reuse the same C API operation while avoiding serialization and a round trip to a provider process. That benefit has to justify another runtime in the editor process and the ongoing cost of packaging, testing, and maintaining its bindings.

## What the prototype supports

An enabled build can run inline Python or a selected range with `:pynative`. It can also load this example as `init.py`. The names shown are experimental.

```python
import vim

def greet():
    vim.nvim_set_current_line("Hello from Python")

vim.keymap.set("n", "<leader>h", greet)
```

- **Bindings.** The existing API generator supplies function records to a Python emitter. It currently generates the wrappers for `nvim_get_current_line` and `nvim_set_current_line`. The two wrappers call the existing C APIs. They copy editor-owned results into Python objects, translate editor errors, and honor the setter's text lock. [Binding decision](https://github.com/mayurathavale18/nvim-python-native/blob/01f13282db7cf53483411ad84f54f752397297d5/docs/python-native/adr/0004-generated-python-api-bindings.md)
- **Callbacks.** Keymaps and autocommands call Python on the editor thread. Worker threads can submit work through `vim.schedule()` for execution on that thread. A queued call holds its callable until execution. A registration holds its callable until removal. Normal shutdown closes scheduling, drains accepted work, releases registrations, and finalizes CPython. [Scheduling decision](https://github.com/mayurathavale18/nvim-python-native/blob/01f13282db7cf53483411ad84f54f752397297d5/docs/python-native/adr/0005-python-callback-scheduling.md)
- **Startup.** The prototype accepts `-u /path/to/init.py` and tries `init.py` after `init.lua` and `init.vim` within each config directory. It also loads `plugin/**/*.py` after Vimscript and Lua files in each runtime or package directory. Config and `:pynative` share a persistent namespace. Each plugin gets its own module. [Config decision](https://github.com/mayurathavale18/nvim-python-native/blob/01f13282db7cf53483411ad84f54f752397297d5/docs/python-native/adr/0006-python-startup-config.md) · [Plugin decision](https://github.com/mayurathavale18/nvim-python-native/blob/01f13282db7cf53483411ad84f54f752397297d5/docs/python-native/adr/0007-python-runtime-plugins.md)

The editor initializes one main interpreter using isolated CPython configuration with `site` startup disabled. A C bridge separates the Python headers from Neovim's configuration headers. The runtime attaches the editor's Python thread state when entering Python and detaches it when returning to the editor loop. [Source-linked architecture](https://github.com/mayurathavale18/nvim-python-native/blob/01f13282db7cf53483411ad84f54f752397297d5/docs/python-native/ARCHITECTURE.md)

## Evidence so far

| Path for `nvim_get_current_line()` | Median time per call across five runs |
| --- | ---: |
| Embedded Python | 0.058–0.060 µs |
| Synchronous `:python3` provider | 10.292–10.594 µs |

The median latency ratio was 172–180× for repeated synchronous reads of a single short line. Both paths ran against the same ARM64 macOS Release build using CPython 3.15.2, with pynvim 0.6.0 on the provider path. After warmup, each run measured nine batches of 10,000 calls per path and took the median of the batch means. The timed loop excluded editor startup and provider launch. The next useful measurements are representative plugin workloads, batched RPC, startup cost, and memory overhead. [Benchmark script](https://github.com/mayurathavale18/nvim-python-native/blob/01f13282db7cf53483411ad84f54f752397297d5/docs/python-native/benchmarks/current_line.py) · [Recorded results](https://github.com/mayurathavale18/nvim-python-native/blob/01f13282db7cf53483411ad84f54f752397297d5/docs/python-native/PROGRESS.md#checkpoint-09--regression-tests-benchmarks-sanitizers-and-ci)

The focused regression spec passed with native Python ON and OFF. It uses a fixture to verify `:python3` provider dispatch. Both Ubuntu ASan/UBSan jobs passed with leak detection enabled. On macOS, Apple Clang's sanitizer runtime required leak detection to be disabled. Those checks cover the instrumented Neovim build and bridge. The linked CPython and reused native dependencies are prebuilt. [Regression spec](https://github.com/mayurathavale18/nvim-python-native/blob/01f13282db7cf53483411ad84f54f752397297d5/test/functional/core/python_native_spec.lua) · [Linux CI run](https://github.com/mayurathavale18/nvim-python-native/actions/runs/46817484801)

## Current limitations and costs

- **API coverage and compatibility.** Generated bindings cover only the two line APIs. The prototype has handwritten callback entry points, global normal-mode callable keymaps, and autocommand data conversion for ordinary API values. Expression and buffer-local keymaps, cross-runtime Lua references, and compatibility with existing pynvim plugin abstractions are outside this slice.
- **Concurrency and isolation.** Editor APIs require the editor thread. A long Python callback can delay input handling. The runtime captures Python streams around editor entry points. Background threads and direct file-descriptor writes can bypass that capture. Embedded plugins share Neovim's address space, and a native extension crash can take down the editor.
- **Builds and packages.** The ON build adds a CPython development and runtime dependency. Editor startup initializes CPython before user configuration, so its startup and memory costs apply even to sessions that never run Python code. The CMake minimum check permits Python 3.8 and newer. The supported versions and platforms, distribution policy, and handling of site packages, virtual environments, and native extensions still need decisions and validation.

## Questions raised in the upstream proposal

Would Neovim consider reviewing a small, default-OFF slice with the interpreter lifecycle, an explicit execution command, and a generated getter and setter? The fork can continue to exercise scheduling, startup discovery, and plugins while that foundation is reviewed.

1. What would justify the dependency and maintenance cost? In particular, which workloads and startup or memory budgets should govern the decision?
2. What platform, CPython version, and CI coverage would an optional in-process runtime need?
3. What public API naming and compatibility guarantees would be appropriate? Should automatic `init.py` and Python plugin discovery require a separate opt-in from linking CPython?
