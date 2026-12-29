-- One line of UTF-8 text with a caret. Positions are bytes, always at the start
-- of a character.
local utf8 = require("utf8")

local TextInput = {}
TextInput.__index = TextInput

function TextInput.new(limit)
  return setmetatable({ text = "", caret = 0, limit = limit or 160 }, TextInput)
end

function TextInput:insert(text)
  if not utf8.len(text) then return false end
  text = text:gsub("[%z\1-\31\127]+", " ")
  local room = self.limit - utf8.len(self.text)
  if room <= 0 or text == "" then return false end
  if utf8.len(text) > room then text = text:sub(1, utf8.offset(text, room + 1) - 1) end
  self.text = self.text:sub(1, self.caret) .. text .. self.text:sub(self.caret + 1)
  self.caret = self.caret + #text
  return true
end

function TextInput:left()
  if self.caret > 0 then self.caret = utf8.offset(self.text, -1, self.caret + 1) - 1 end
end

function TextInput:right()
  if self.caret < #self.text then self.caret = utf8.offset(self.text, 2, self.caret + 1) - 1 end
end

function TextInput:home() self.caret = 0 end
function TextInput:finish() self.caret = #self.text end

function TextInput:backspace()
  local stop = self.caret
  self:left()
  self.text = self.text:sub(1, self.caret) .. self.text:sub(stop + 1)
end

function TextInput:delete()
  local start = self.caret
  self:right()
  self.text = self.text:sub(1, start) .. self.text:sub(self.caret + 1)
  self.caret = start
end

function TextInput:clear() self.text, self.caret = "", 0 end

function TextInput:trimmed() return (self.text:gsub("^%s+", ""):gsub("%s+$", "")) end

function TextInput:before() return self.text:sub(1, self.caret) end

return TextInput
