-- The interface's side of the model. It has at most one live request; a reply
-- with any other id arrived late and is dropped.
--
-- transport: send(message), poll() -> event or nil, cancel(id), stage(), close()
local Brain = {}
Brain.__index = Brain

Brain.REPLY_SECONDS = 30  -- the runtime stops a reply before this (native_transport)

-- state: "loading", "ready" or "unavailable"
function Brain.new(transport)
  return setmetatable({ transport = transport, state = "loading", next_id = 1, live = nil, waited = 0 }, Brain)
end

function Brain:thinking() return self.live ~= nil end

function Brain:ask(text)
  if self.state ~= "ready" or self.live then return false end
  self.live, self.waited = self.next_id, 0
  self.next_id = self.next_id + 1
  self.transport.send({ type = "ask", id = self.live, text = text })
  return true
end

function Brain:cancel()
  if not self.live then return false end
  self.transport.cancel(self.live)
  self.live = nil
  return true
end

-- The live request's outcome, { status, text }, or nil.
function Brain:update(dt)
  local outcome
  while true do
    local event = self.transport.poll()
    if not event then break end
    if event.type == "ready" then
      self.state = "ready"
    elseif event.type == "unavailable" then
      self.state, self.reason, self.detail = "unavailable", event.reason, event.detail
      if self.live then outcome, self.live = { status = "failed" }, nil end
    elseif event.type == "reply" and event.id == self.live then
      self.live, outcome = nil, { status = event.status, text = event.text }
    end
  end
  if self.live then
    self.waited = self.waited + dt
    if self.waited > Brain.REPLY_SECONDS then
      self:cancel()
      outcome = { status = "timeout" }
    end
  end
  return outcome
end

function Brain:stage() return self.transport.stage and self.transport.stage() or 0 end

function Brain:close()
  self:cancel()
  self.transport.close()
end

return Brain
