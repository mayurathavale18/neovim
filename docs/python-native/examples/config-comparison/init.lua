local api = vim.api
local marks = { ['- [ ]'] = '- [x]', ['- [x]'] = '- [ ]' }

local function toggle_task()
  local line = api.nvim_get_current_line()
  local mark = marks[line:sub(1, 5)]
  if mark and line:sub(6, 6) == ' ' then
    api.nvim_set_current_line(mark .. line:sub(6))
  end
end

vim.keymap.set('n', '<leader>x', toggle_task)
