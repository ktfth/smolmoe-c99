-- The clay pot, the seed and what grows from it.
local shapes = require("app.shapes")
local theme = require("app.theme")
local Simulation = require("app.simulation")

local plant = {}

plant.RIM = 86 -- height of the soil above the bench

local pot
local function smooth(t)
  t = math.max(0, math.min(1, t))
  return t * t * (3 - 2 * t)
end

local function draw_seed(growth)
  local g = love.graphics
  local crack = smooth(growth / 0.4)
  g.push()
  g.translate(0, -5)
  g.rotate(-0.35)
  theme.set(theme.rgb("4A2C14"))
  g.ellipse("fill", 0, 1.5, 15, 10.5)
  theme.set(theme.rgb("B77F42"))
  g.ellipse("fill", 0, 0, 14, 9.5)
  theme.set(theme.rgb("E9C288"), 0.9)
  g.ellipse("fill", -4, -3.5, 6, 2.6)
  if crack > 0 then
    theme.set(theme.rgb("A9DB6B"))
    shapes.taper({ -2, -8, 2, -3, -1, 2, 3, 7 }, 1 + crack * 3.4, 0.6)
  end
  g.pop()
end

local function draw_stem(growth, time, joy)
  local rise = smooth((growth - Simulation.SPROUT * 0.72) / (1 - Simulation.SPROUT * 0.72))
  if rise <= 0 then return end
  local g = love.graphics
  local height = 26 + 118 * rise
  local sway = math.sin(time * 1.25) * (2 + 5 * rise) + math.sin(time * 9) * joy * 5
  local tip_x, tip_y = sway + 5, -height
  local curve = shapes.bezier(0, 2, -9 * rise, -height * 0.4, 12 * rise + sway * 0.3, -height * 0.7, tip_x, tip_y)
  local wide = 4 + 5 * rise
  theme.set(theme.rgb("2F5A25"))
  shapes.taper(curve, wide + 2.4, wide * 0.55 + 2)
  theme.set(theme.rgb("7DBB4C"))
  shapes.taper(curve, wide, wide * 0.55)

  g.setColor(1, 1, 1)
  local function at(t)
    local index = math.max(1, math.min(#curve / 2, math.floor(t * (#curve / 2 - 1)) + 1))
    return curve[index * 2 - 1], curve[index * 2]
  end
  local flutter = math.sin(time * 1.9) * 0.05
  local function pair(t, open, size, angle)
    if open <= 0 then return end
    local x, y = at(t)
    local length = size * open
    shapes.leaf(x, y, -angle + flutter, length, length * 0.62)
    g.push()
    g.translate(x, y)
    g.scale(-1, 1)
    shapes.leaf(0, 0, -angle * 0.86 - flutter, length * 0.94, length * 0.6)
    g.pop()
  end
  pair(0.42, smooth((rise - 0.45) / 0.35), 62, 0.18)
  pair(0.70, smooth((rise - 0.68) / 0.32), 54, 0.42)
  pair(1, 0.45 + 0.55 * smooth(rise / 0.35), 46, 0.62)
end

-- x, y: the pot's foot on the bench.
function plant.draw(sim, x, y, time, joy)
  local g = love.graphics
  pot = pot or shapes.turned({
    { -92, 65, 1.18 }, { -89, 67, 1.12 }, { -72, 66, 0.96 }, { -69, 64, 0.62 }, { -67, 57, 0.55 }, { -60, 56, 0.86 },
    { -8, 43, 0.92 }, { -2, 42, 0.72 }, { 1, 39, 0.5 },
  }, { 0.86, 0.45, 0.29 })
  g.setColor(0.10, 0.02, 0.02, 0.6)
  shapes.spot(x + 6, y, 92, 20)
  g.push()
  g.translate(x, y)

  g.setColor(1, 1, 1)
  g.draw(pot)
  -- The mouth, seen from a little above; the soil darkens with water.
  theme.set(theme.rgb("F0A27B"))
  g.ellipse("fill", 0, -91, 65, 15)
  theme.set(theme.rgb("7A3522"))
  g.ellipse("fill", 0, -91, 59, 12.4)
  local wet = smooth(sim.moisture / 0.75)
  g.setColor(0.42 - 0.26 * wet, 0.27 - 0.17 * wet, 0.16 - 0.10 * wet)
  g.ellipse("fill", 0, -89.6, 56, 10.6)
  g.setColor(0.56 - 0.34 * wet, 0.38 - 0.23 * wet, 0.24 - 0.13 * wet)
  g.ellipse("fill", 0, -91, 36, 6)
  g.setColor(0.75, 0.93, 1, 0.20 * wet)
  g.ellipse("fill", -30, -89, 12, 2.2)
  g.ellipse("fill", 31, -87, 9, 1.8)

  g.push()
  g.translate(0, -92)
  if sim.growth < 0.75 then draw_seed(sim.growth) end
  draw_stem(sim.growth, time, joy)
  g.pop()

  g.pop()
end

return plant
