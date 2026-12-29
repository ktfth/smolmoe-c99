-- The rules between the visitor, the model and the greenhouse. No drawing here.
--
-- Everything that changes the greenhouse goes through start(): a direct button,
-- or the visitor's click on a suggestion. A direct action, a restart or a new
-- request always drops whatever the model was still thinking about.
local actions = require("app.actions")
local Simulation = require("app.simulation")
local TextInput = require("app.text_input")

local Game = {}
Game.__index = Game

-- Pingo's places on the bench, in scene units (scene.lua: 856 x 640).
Game.HOME_X, Game.PLANT_X = 218, 612
local WORK_X = 404
local WALK_SPEED = 170
local LAMP_SECONDS = 7

local HELP = "Eu sei regar, acender a lâmpada e inspecionar a semente. Me peça uma coisa de cada vez."
local UNCLEAR = "Não entendi bem. Posso regar, iluminar ou inspecionar. Qual dessas você quer?"

function Game.new(brain)
  local game = setmetatable({ brain = brain, input = TextInput.new(160), time = 0 }, Game)
  game:reset()
  game:say("Oi, eu sou o Pingo! Esta semente precisa de água e de luz. Me ajuda a cuidar dela?", "happy")
  return game
end

function Game:reset()
  self.sim = Simulation.new()
  self.robot = { x = Game.HOME_X, facing = 1, walking = false, stride = 0, arm = 0, lean = 0 }
  self.act, self.suggestion = nil, nil
  self.lamp, self.lamp_left, self.pouring = 0, 0, 0
  self.celebrated, self.grown, self.celebration = false, false, 0
end

function Game:say(text, mood)
  self.speech = { text = text, mood = mood or "neutral", age = 0 }
end

function Game:busy() return self.act ~= nil end
function Game:thinking() return self.brain:thinking() end

function Game:restart()
  self.brain:cancel()
  self:reset()
  self:say("Vaso novo, semente nova. Por onde começamos?", "happy")
end

function Game:cancel()
  if self.brain:cancel() then
    self:say("Tudo bem, deixei pra lá. O que você quer fazer?")
  elseif self.suggestion then
    self:dismiss()
  end
end

-- What the visitor typed goes to the model, which only picks an action's name.
function Game:submit()
  local text = self.input:trimmed()
  if text == "" or self:thinking() then return false end
  if self.brain.state == "loading" then
    self:say("Ainda estou acordando! Enquanto isso, use os botões aqui embaixo.")
    return false
  elseif self.brain.state ~= "ready" then
    self:say("Sem o modelo eu não entendo texto, mas os botões aqui embaixo funcionam.", "unsure")
    return false
  end
  self.suggestion = nil
  if not self.brain:ask(text) then return false end
  self.input:clear()
  self:say("Hmm, deixa eu pensar…", "thinking")
  return true
end

function Game:receive(outcome)
  if outcome.status == "timeout" then
    return self:say("Demorei demais para pensar. Tente de novo ou use os botões.", "unsure")
  elseif outcome.status == "failed" then
    return self:say("Tive um problema para pensar. Os botões continuam funcionando.", "unsure")
  end
  local action = outcome.status == "ok" and actions.parse(outcome.text) or nil
  if not action then return self:say(UNCLEAR, "unsure") end
  if not actions.needs_confirmation(action) then return self:perform(action) end
  local refusal = self.sim:refusal(action)
  if refusal then return self:say(refusal, "unsure") end
  self.suggestion = action
  self:say(action == "REGAR" and "Entendi! Quer que eu regue a semente?" or "Entendi! Quer que eu acenda a lâmpada?")
end

function Game:confirm()
  if not self.suggestion or self:busy() then return false end
  local action = self.suggestion
  self.suggestion = nil
  return self:start(action)
end

function Game:dismiss()
  if not self.suggestion then return false end
  self.suggestion = nil
  self:say("Combinado, não vou mexer em nada.")
  return true
end

-- A direct button. Anything still pending from the model no longer applies.
function Game:choose(action)
  if actions.needs_confirmation(action) and self:busy() then return false end
  self.brain:cancel()
  self.suggestion = nil
  return self:perform(action)
end

function Game:perform(action)
  if action == "AJUDA" then
    self:say(HELP)
    return true
  elseif action == "INSPECIONAR" then
    self:say(self.sim:report(), self.sim:growing() and "happy" or "neutral")
    if not self:busy() then self.act = { name = "INSPECIONAR", step = "look", left = 1.4 } end
    return true
  end
  return self:start(action)
end

function Game:start(action)
  local refusal = self.sim:refusal(action)
  if refusal then
    self:say(refusal, "unsure")
    return false
  end
  self.act = { name = action, step = "go" }
  self:say(action == "REGAR" and "Regador na mão, lá vou eu!" or "Vou acender a lâmpada!", "happy")
  return true
end

local function approach(value, target, step)
  if value < target then return math.min(target, value + step) end
  return math.max(target, value - step)
end

local function walk(robot, target, dt)
  if robot.x == target then
    robot.walking = false
    return true
  end
  robot.walking, robot.facing = true, target > robot.x and 1 or -1
  robot.x = approach(robot.x, target, WALK_SPEED * dt)
  robot.stride = robot.stride + dt
  return false
end

function Game:update_act(dt)
  local act, robot = self.act, self.robot
  if act.name == "INSPECIONAR" then
    act.left = act.left - dt
    robot.lean = approach(robot.lean, act.left > 0.35 and 1 or 0, dt * 4)
    if act.left <= 0 then self.act = nil end
  elseif act.step == "go" then
    if walk(robot, WORK_X, dt) then act.step = "raise" end
  elseif act.step == "raise" then
    robot.arm = approach(robot.arm, 1, dt * 2.6)
    if robot.arm == 1 then
      act.step = "work"
      if act.name == "REGAR" then
        act.left = 2.0
        self.sim:water()
      else
        act.left = 0.9
        self.lamp_left = LAMP_SECONDS
        self.sim:shine()
      end
    end
  elseif act.step == "work" then
    act.left = act.left - dt
    self.pouring = approach(self.pouring, act.name == "REGAR" and act.left > 0.25 and 1 or 0, dt * 5)
    if act.left <= 0 then act.step, self.pouring = "lower", 0 end
  elseif act.step == "lower" then
    robot.arm = approach(robot.arm, 0, dt * 2.6)
    if robot.arm == 0 then act.step = "return" end
  elseif walk(robot, Game.HOME_X, dt) then
    robot.facing = 1
    self.act = nil
    if not self.suggestion and not self:thinking() then self:say(self.sim:report(), "happy") end
  end
end

function Game:update(dt)
  self.time = self.time + dt
  self.speech.age = self.speech.age + dt
  local outcome = self.brain:update(dt)
  if outcome then self:receive(outcome) end
  if self.act then self:update_act(dt) end
  self.sim:update(dt)
  self.lamp_left = math.max(0, self.lamp_left - dt)
  self.lamp = approach(self.lamp, self.lamp_left > 0 and 1 or 0, dt * 1.6)
  self.celebration = math.max(0, self.celebration - dt)

  -- News waits for a quiet moment, so it never covers a question.
  local quiet = not self.act and not self.suggestion and not self:thinking()
  if self.sim:sprouted() and not self.celebrated and quiet then
    self.celebrated, self.celebration = true, 4
    self:say("Olha só, brotou! Continue cuidando para ele virar uma planta.", "happy")
  elseif self.sim.growth >= 1 and not self.grown and quiet then
    self.grown, self.celebration = true, 4
    self:say("Conseguimos! Virou uma planta linda. Obrigado pela ajuda!", "happy")
  end
end

function Game:mission()
  if self.sim.growth >= 1 then return "Missão cumprida: a planta cresceu!" end
  if self.sim:sprouted() then return "Mantenha água e luz para ele crescer." end
  return "Dê água e luz para a semente brotar."
end

return Game
