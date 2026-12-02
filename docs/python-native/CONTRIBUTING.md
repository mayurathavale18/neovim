# Contributing to native Python in Neovim

The prototype lives on the fork's `feat/python-native` branch. Start with the design proposal for the scope and the architecture notes for the source paths. The build and test steps below are for macOS and Linux. [Experimental branch](https://github.com/mayurathavale18/neovim/tree/feat/python-native) · [Design proposal](DESIGN_PROPOSAL.md) · [Architecture](ARCHITECTURE.md)

## Build with native Python ON and OFF

Clone the experimental branch and run the remaining commands from its repository root.

```sh
git clone --branch feat/python-native https://github.com/mayurathavale18/neovim.git nvim-python-native
cd nvim-python-native
```

Use a C compiler, CMake 3.16 or newer, Ninja, and the platform prerequisites in Neovim's build guide. The ON build also needs CPython headers and a linkable Python library for the same architecture as Neovim. The Ubuntu CI job installs `python3-dev`. CMake accepts Python 3.8 or newer, and `-DPython3_ROOT_DIR=/path/to/python/prefix` can point discovery at a particular installation. [Neovim build prerequisites](../../BUILD.md#build-prerequisites) · [CI workflow](../../.github/workflows/python-native.yml)

Build the shared Neovim dependencies once. If your checkout already has a working `.deps/usr`, reuse it and skip this block.

```sh
cmake -S cmake.deps -B .deps -G Ninja -DCMAKE_BUILD_TYPE=Debug
cmake --build .deps --parallel 4
```

Create two scratch build trees with their own CMake caches and editor binaries. Run the binaries directly from these directories.

```sh
repo=$PWD
scratch=$(mktemp -d /tmp/nvim-python.XXXXXXXX)

(
  set -e
  for mode in ON OFF; do
    cmake -S "$repo" -B "$scratch/$mode" -G Ninja -DCMAKE_BUILD_TYPE=Debug \
      "-DENABLE_PYTHON_NATIVE=$mode" "-DDEPS_PREFIX=$repo/.deps/usr"
    CCACHE_DISABLE=1 cmake --build "$scratch/$mode" --target nvim_bin --parallel 4
  done
)
```

The ON smoke check prints `native Python OK`. The OFF check reports `Native Python is disabled in this build`.

```sh
for mode in ON OFF; do
  VIMRUNTIME="$repo/runtime" NVIM_LOG_FILE="$scratch/$mode/smoke.log" \
    "$scratch/$mode/bin/nvim" --headless -u NONE -i NONE -n \
    -c 'pynative import vim; print("native Python OK")' -c 'qa!'
done
```

## Run the regression tests

Use the same `scratch` value from the build step. The harness launches an embedded editor and uses local sockets for test sessions.

```sh
(
  set -e
  for mode in ON OFF; do
    TEST_FILE=test/functional/core/python_native_spec.lua CCACHE_DISABLE=1 \
      cmake --build "$scratch/$mode" --target functionaltest --parallel 4
  done
)
```

The current baseline is five tests with Python ON and three with Python OFF. The spec covers native command execution, the existing provider route, startup and plugin loading, worker callbacks, and autocommand cleanup. The provider test uses a fixture, so the focused spec runs without installing `pynvim`. Linux CI runs the same spec under ASan and UBSan with leak detection enabled. [Functional spec](../../test/functional/core/python_native_spec.lua) · [Recorded results](PROGRESS.md#checkpoint-09--regression-tests-benchmarks-sanitizers-and-ci)

## Pick a first task

**Start with config precedence.** Add a test beside the existing startup case. Create a fresh config directory with `init.lua` that sets an editor variable and `init.py` that registers a mapping. Assert that the Lua variable is set, `$MYVIMRC` points to `init.lua`, and the Python mapping is absent. Run the test in both build modes. This is a small change confined to the Lua test harness. [Startup fixture](../../test/functional/core/python_native_spec.lua) · [Config discovery](../../src/nvim/main.c)

Two other small tasks are worth considering.

- **Keymap ownership.** Add a test that drops the caller's reference to a Python callable, replaces its mapping, and verifies through `weakref` that the old callable was released. [Keymap implementation](../../src/nvim/mapping.c) · [Keymap architecture](ARCHITECTURE.md#python-keymaps)
- **Callback error handling.** Queue a Python callback that raises and another that edits the buffer. Check that the error reaches Neovim's messages and that the later callback still runs. [Python runner](../../src/nvim/python/runtime.c) · [Scheduling decision](adr/0005-python-callback-scheduling.md)

Check the fork's issues for overlapping work. In a contribution, include the behavior you exercised, the build modes you tested, and the failing output if you found a regression. [Fork issue tracker](https://github.com/mayurathavale18/neovim/issues)
