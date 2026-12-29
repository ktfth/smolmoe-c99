-- The greenhouse itself: water, light and a seed. Pure and deterministic; the
-- interface and Pingo's answers read it, and only water() and light() feed it.
local Simulation = {}
Simulation.__index = Simulation

local DRY, SOAKED = 0.38, 0.84
local DIM, BRIGHT = 0.38, 0.90
local WATER, LIGHT = 0.32, 0.34
local START_MOISTURE, START_LIGHT = 0.16, 0.14 -- drying never goes below these
local SPROUT = 0.45           -- growth at which the sprout leaves the soil
local GROW_SECONDS = 26       -- from seed to young plant in good conditions
local MOISTURE_LOSS, LIGHT_LOSS = 0.0040, 0.0048

Simulation.SPROUT = SPROUT
Simulation.GOOD_MOISTURE = { DRY, SOAKED }
Simulation.GOOD_LIGHT = { DIM, BRIGHT }

local function clamp(x) return math.max(0, math.min(1, x)) end

function Simulation.new()
  return setmetatable({ moisture = START_MOISTURE, light = START_LIGHT, growth = 0, pending_water = 0, pending_light = 0 }, Simulation)
end

-- Why an action would hurt, or nil when it is fine.
function Simulation:refusal(action)
  if action == "REGAR" and self.moisture + self.pending_water >= 0.60 then
    return "A terra já está bem molhada. Vamos esperar um pouco antes de regar de novo."
  elseif action == "ILUMINAR" and self.light + self.pending_light >= 0.62 then
    return "A semente já recebeu bastante luz. Vamos deixar a lâmpada descansar."
  end
end

-- Water and light arrive over a few seconds, as they pour.
function Simulation:water() self.pending_water = self.pending_water + WATER end
function Simulation:shine() self.pending_light = self.pending_light + LIGHT end

local function absorb(self, pending, value, rate, dt)
  local step = math.min(self[pending], rate * dt)
  self[pending] = self[pending] - step
  self[value] = clamp(self[value] + step)
end

function Simulation:update(dt)
  absorb(self, "pending_water", "moisture", 0.16, dt)
  absorb(self, "pending_light", "light", 0.11, dt)
  self.moisture = math.max(math.min(self.moisture, START_MOISTURE), self.moisture - MOISTURE_LOSS * dt)
  self.light = math.max(math.min(self.light, START_LIGHT), self.light - LIGHT_LOSS * dt)
  if self:growing() then self.growth = clamp(self.growth + dt / GROW_SECONDS) end
end

function Simulation:growing()
  return self.growth < 1 and self:moisture_state() == "good" and self:light_state() == "good"
end

function Simulation:moisture_state()
  return self.moisture < DRY and "low" or self.moisture > SOAKED and "high" or "good"
end

function Simulation:light_state()
  return self.light < DIM and "low" or self.light > BRIGHT and "high" or "good"
end

function Simulation:sprouted() return self.growth >= SPROUT end

function Simulation:stage()
  if self.growth >= 1 then return "Planta jovem" end
  if self:sprouted() then return "Broto" end
  if self.growth > 0 then return "Germinando" end
  return "Semente"
end

function Simulation:moisture_label()
  return ({ low = "Seca", good = "Boa", high = "Encharcada" })[self:moisture_state()]
end

function Simulation:light_label()
  return ({ low = "Pouca", good = "Boa", high = "Demais" })[self:light_state()]
end

local function percent(x) return math.floor(x * 100 + 0.5) .. "%" end

-- What Pingo reports: always the state above, never the model's words.
function Simulation:report()
  local soil = "Umidade em " .. percent(self.moisture) .. " e luz em " .. percent(self.light) .. ". "
  local dry, dim = self:moisture_state() == "low", self:light_state() == "low"
  local plant = self:sprouted() and "O broto" or "A semente"
  if self.growth >= 1 then return soil .. "A planta está forte e saudável!" end
  if dry and dim then return soil .. plant .. " precisa de água e de luz." end
  if dry then return soil .. "A terra está seca: falta água." end
  if dim then return soil .. "Está escuro: falta luz." end
  if self:moisture_state() == "high" then return soil .. "Tem água demais; é só esperar secar." end
  if self:light_state() == "high" then return soil .. "Tem luz demais; é só esperar." end
  return soil .. plant .. " está crescendo bem!"
end

return Simulation
