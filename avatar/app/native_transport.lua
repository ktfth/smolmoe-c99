-- Brain's transport over the worker thread and libpingo.
local native = require("app.native")

local transport = {}

local MODELS = {
  "models/qwen2.5-1.5b-instruct/model.smoe",
  "build/distillation/qwen2.5-1.5b-instruct/model.smoe",
}

local function exists(path)
  local file = io.open(path, "rb")
  if file then file:close() end
  return file ~= nil
end

local function root()
  return os.getenv("PINGO_ROOT") or (love.filesystem.getSource() .. "/..")
end

local function library_path()
  local name = love.system.getOS() == "OS X" and "libpingo.dylib" or "libpingo.so"
  return os.getenv("PINGO_LIB") or (root() .. "/build/avatar/" .. name)
end

local function model_path()
  local chosen = os.getenv("PINGO_MODEL")
  if chosen and chosen ~= "" then
    -- As typed, or from the project's folder; a missing one is reported, not replaced.
    local from_root = root() .. "/" .. chosen
    if not exists(chosen) and exists(from_root) then return from_root end
    return chosen
  end
  for _, path in ipairs(MODELS) do
    if exists(root() .. "/" .. path) then return root() .. "/" .. path end
  end
end

-- A transport that only says why there is no model.
function transport.unavailable(reason, detail)
  local event = { type = "unavailable", reason = reason, detail = detail }
  return {
    send = function() end,
    cancel = function() end,
    close = function() end,
    poll = function()
      local once = event
      event = nil
      return once
    end,
  }
end

function transport.open()
  local library = library_path()
  if not exists(library) then return transport.unavailable("library", library) end
  local model = model_path()
  if not model then return transport.unavailable("model", MODELS[1]) end
  local lib, why = native.load(library)
  if not lib then return transport.unavailable("library", why) end
  local source, missing = love.filesystem.read("manual.txt")
  if not source then return transport.unavailable("manual", missing) end

  local requests, events = love.thread.newChannel(), love.thread.newChannel()
  local thread = love.thread.newThread("app/worker.lua")
  thread:start(requests, events, {
    library = library, model = model, manual = source, timeout_ms = 25000,
    threads = math.max(0, math.floor(tonumber(os.getenv("PINGO_THREADS")) or 0)),
  })
  return {
    send = function(message) requests:push(message) end,
    cancel = function(id) lib.pingo_cancel(id) end,
    stage = function() return lib.pingo_stage() end,
    poll = function()
      return events:pop()
    end,
    -- The worker is waited for: leaving while it uses the library would crash.
    close = function()
      requests:push({ type = "quit" })
      thread:wait()
    end,
  }
end

return transport
