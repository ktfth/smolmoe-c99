-- The four things a visitor can ask for. The model's text only ever selects one
-- of these names: anything else is nil and does nothing.
local actions = {}

actions.names = { "REGAR", "ILUMINAR", "INSPECIONAR", "AJUDA" }

local known = {}
for _, name in ipairs(actions.names) do known[name] = true end

-- Changes the greenhouse, so a suggestion needs a click first.
local changes = { REGAR = true, ILUMINAR = true }

function actions.parse(text)
  if type(text) ~= "string" or #text > 64 then return nil end
  local word = text:match("^%s*(%u+)%s*$")
  return word and known[word] and word or nil
end

function actions.needs_confirmation(name)
  return changes[name] == true
end

return actions
