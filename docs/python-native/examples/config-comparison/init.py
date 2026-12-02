import vim

marks = {'- [ ]': '- [x]', '- [x]': '- [ ]'}


def toggle_task():
    line = vim.nvim_get_current_line()
    mark = marks.get(line[:5])
    if mark and line[5:6] == ' ':
        vim.nvim_set_current_line(mark + line[5:])


vim.keymap.set('n', '<leader>x', toggle_task)
