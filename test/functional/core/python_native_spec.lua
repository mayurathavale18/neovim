local t = require('test.testutil')
local n = require('test.functional.testnvim')()

local describe, it = t.describe, t.it
local clear, command = n.clear, n.command
local eq, matches = t.eq, t.matches

describe('native Python', function()
  it('uses the configured runtime for :pynative', function()
    clear()
    if t.paths.python_native_enabled then
      command('pynative import vim; total = 40')
      n.api.nvim_buf_set_lines(0, 0, -1, false, { 'total += 2', 'print(total)' })
      eq('42\n', n.exec_capture('1,2pynative'))
      command('pynative vim.nvim_set_current_line("café")')
      eq('café', n.api.nvim_get_current_line())
      matches(
        'ValueError: native failure',
        t.pcall_err(command, 'pynative raise ValueError("native failure")')
      )
      eq('42\n', n.exec_capture('pynative print(total)'))
    else
      matches('Native Python is disabled in this build', t.pcall_err(command, 'pynative pass'))
    end
  end)

  it('keeps :python3 on the provider path', function()
    clear()
    local root = t.tmpname(false)
    t.finally(function()
      n.rmdir(root)
    end)
    n.mkdir_p(vim.fs.joinpath(root, 'autoload/provider'))
    t.write_file(
      vim.fs.joinpath(root, 'autoload/provider/python3.vim'),
      [[
        let g:loaded_python3_provider = 2
        function! provider#python3#Call(method, args) abort
          let g:native_test_provider = [a:method, a:args]
        endfunction
      ]]
    )
    n.exec_lua('vim.opt.runtimepath:prepend(...)', root)
    command('python3 print("provider")')
    eq({ 'execute', { 'print("provider")', 1, 1 } }, n.api.nvim_get_var('native_test_provider'))
  end)

  it('loads init.py and Python plugins only when enabled', function()
    local root = t.tmpname(false)
    t.finally(function()
      n.rmdir(root)
    end)
    clear()
    local config = vim.fs.joinpath(root, 'native-test')
    n.mkdir_p(vim.fs.joinpath(config, 'plugin'))
    t.write_file(
      vim.fs.joinpath(config, 'init.py'),
      [[
        import vim
        marker = "init.py"
        vim.keymap.set("n", "gZ", lambda: vim.nvim_set_current_line(marker))
      ]]
    )
    t.write_file(
      vim.fs.joinpath(config, 'plugin/probe.py'),
      [[
        import __main__
        import vim
        assert __main__.marker == "init.py"
        marker = "plugin.py"
        vim.keymap.set("n", "gX", lambda: vim.nvim_set_current_line(marker))
      ]]
    )
    clear { args_rm = { '-u' }, env = { XDG_CONFIG_HOME = root, NVIM_APPNAME = 'native-test' } }
    if t.paths.python_native_enabled then
      command('normal gZ')
      eq('init.py', n.api.nvim_get_current_line())
      command('normal gX')
      eq('plugin.py', n.api.nvim_get_current_line())
    else
      eq('', n.fn.maparg('gZ', 'n'))
      eq('', n.fn.maparg('gX', 'n'))
      eq('', n.eval('v:errmsg'))
    end
  end)

  if t.paths.python_native_enabled then
    it('runs worker callbacks on the editor thread and releases them', function()
      clear()
      n.api.nvim_buf_set_lines(0, 0, -1, false, {
        'import threading, vim, weakref',
        'editor_thread = threading.get_ident()',
        'def worker():',
        '    def update():',
        '        assert threading.get_ident() == editor_thread',
        '        vim.nvim_set_current_line("worker result")',
        '    global callback_ref',
        '    callback_ref = weakref.ref(update)',
        '    vim.schedule(update)',
        'thread = threading.Thread(target=worker)',
        'thread.start()',
      })
      command('1,$pynative')
      eq(true, n.exec_lua([[
        return vim.wait(3000, function()
          return vim.api.nvim_get_current_line() == 'worker result'
        end)
      ]]))
      command('pynative thread.join(timeout=3); assert not thread.is_alive(); assert callback_ref() is None')
    end)

    it('copies autocommand payloads and releases the callable on deletion', function()
      clear()
      command('pynative import vim, weakref; seen = []; fn = lambda ev: seen.append(ev["data"])')
      command('pynative ref = weakref.ref(fn)')
      command(
        'pynative hook = vim.nvim_create_autocmd("User", {"pattern": "NativeTest", "callback": fn})'
      )
      command('pynative del fn')
      n.exec_lua([[
        for i = 1, 2 do
          vim.api.nvim_exec_autocmds('User', { pattern = 'NativeTest', data = { rows = { i, vim.NIL } } })
        end
      ]])
      command('pynative assert seen == [{"rows": [1, None]}, {"rows": [2, None]}]')
      command('pynative vim.nvim_del_autocmd(hook); assert ref() is None')
      command('doautocmd User NativeTest')
      command('pynative assert len(seen) == 2')
    end)
  end
end)
