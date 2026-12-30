-- The model's thread: opens it once, then answers one request at a time.
local requests, events, config = ...

local ffi = require("ffi")
require("love.filesystem")
local native = require("app.native")
local manual = require("app.manual")

local ERR, OUT = 512, 128

local function run()
  local lib, why = native.load(config.library)
  if not lib then return events:push({ type = "unavailable", reason = "library", detail = why }) end
  local parsed, bad = manual.parse(config.manual)
  if not parsed then return events:push({ type = "unavailable", reason = "manual", detail = bad }) end

  local err, out = ffi.new("char[?]", ERR), ffi.new("char[?]", OUT)
  local pingo = lib.pingo_open(config.model, parsed.system, config.threads, err, ERR)
  if pingo == nil then
    return events:push({ type = "unavailable", reason = "model", detail = ffi.string(err) })
  end
  events:push({ type = "ready" })
  while true do
    local message = requests:demand()
    if message.type == "quit" then break end
    local text = manual.message(parsed, message.text)
    local code = lib.pingo_ask(pingo, message.id, text, #text, config.timeout_ms, out, OUT)
    events:push({
      type = "reply", id = message.id, status = native.status[code] or "failed", text = ffi.string(out),
      detail = code == 4 and ffi.string(lib.pingo_error(pingo)) or nil,
    })
  end
  lib.pingo_close(pingo)
end

local ok, problem = pcall(run)
if not ok then events:push({ type = "unavailable", reason = "crash", detail = tostring(problem) }) end
