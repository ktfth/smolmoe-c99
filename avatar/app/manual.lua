-- avatar/manual.txt: comments, the message template and the system prompt.
local manual = {}

function manual.parse(source)
  local kept, template = {}, nil
  source = source:gsub("\r\n", "\n")
  local version = tonumber(source:match("^#[^\n]-vers[^%d\n]*(%d+)"))
  for line in (source .. "\n"):gmatch("(.-)\n") do
    local pattern = line:match("^@pedido (.+)$")
    if pattern then
      template = pattern
    elseif line:sub(1, 1) ~= "#" then
      kept[#kept + 1] = line
    end
  end
  local system = table.concat(kept, "\n"):gsub("^%s+", ""):gsub("%s+$", "")
  if system == "" then return nil, "o manual está vazio" end
  if not template or not template:find("{pedido}", 1, true) then
    return nil, "o manual não tem a linha @pedido"
  end
  return { system = system, template = template, version = version }
end

function manual.message(parsed, request)
  -- A function, so "%" in the request stays as typed.
  return (parsed.template:gsub("{pedido}", function() return request end))
end

return manual
