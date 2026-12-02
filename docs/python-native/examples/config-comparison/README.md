# One Neovim keymap in Lua and Python

Both configs bind `<leader>x` to a callback that toggles the Markdown task on the
current line. The Lua version uses `vim.api`. The Python version imports the
fork's built-in `vim` module and calls the editor through embedded CPython.

From the repository root, point `NVIM` at your experimental build with
`ENABLE_PYTHON_NATIVE=ON`. Both commands use the same presentation settings.

```sh
export NVIM=/absolute/path/to/your/ON/build/bin/nvim
export VIMRUNTIME="$PWD/runtime"
cd docs/python-native/examples/config-comparison

"$NVIM" --noplugin -i NONE -n --cmd 'let mapleader = ","' \
  -u init.lua -c 'set number cursorline' -c 'aboveleft split init.lua' \
  -c 'wincmd j' -c '4' workflow.md

"$NVIM" --noplugin -i NONE -n --cmd 'let mapleader = ","' \
  -u init.py -c 'set number cursorline' -c 'aboveleft split init.py' \
  -c 'wincmd j' -c '4' workflow.md
```

Press `,x` on the highlighted task to check it, then press `,x` again to uncheck
it. Use `:qa!` to leave the fixture unchanged. See the
[contributor guide](../../CONTRIBUTING.md) for build instructions.
