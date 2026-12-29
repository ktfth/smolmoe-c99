-- The greenhouse picture: background, lamp, plant, Pingo, water and light. Drawn
-- in a 856 x 640 space; the interface places it.
local shapes = require("app.shapes")
local theme = require("app.theme")
local robot = require("app.robot")
local plant = require("app.plant")
local Game = require("app.game")

local scene = { WIDTH = 856, HEIGHT = 640 }

local W, H = scene.WIDTH, scene.HEIGHT
local FEET_Y, POT_Y = 487, 492
local LAMP_Y = 168
local background
local drops, splashes, motes, sparks = {}, {}, {}, {}
local random

function scene.load(seed)
  random = love.math.newRandomGenerator(seed)
  local ok, image = pcall(love.graphics.newImage, "assets/greenhouse.png", { mipmaps = true })
  background = ok and image or nil
  robot.load()
  scene.reset()
  motes = {}
  for i = 1, 26 do
    motes[i] = { x = random:random() * W, y = random:random() * H * 0.8, speed = 3 + random:random() * 6,
      phase = random:random() * 6.3, size = 2 + random:random() * 3.5 }
  end
end

function scene.reset() drops, splashes, sparks = {}, {}, {} end

local owed = 0

function scene.update(game, dt)
  for _, mote in ipairs(motes) do
    mote.y = mote.y - mote.speed * dt
    if mote.y < -10 then mote.y = H * 0.8 end
  end
  if game.pouring > 0.2 then
    local from_x, from_y = robot.spout(game.robot, game.robot.x, FEET_Y)
    owed = owed + dt * 95 * game.pouring
    while owed >= 1 do
      owed = owed - 1
      drops[#drops + 1] = {
        x = from_x + random:random() * 10 - 5, y = from_y + random:random() * 6,
        vx = 34 + random:random() * 34, vy = 10 + random:random() * 20, size = 2 + random:random() * 1.8,
      }
    end
  end
  local floor = POT_Y - plant.RIM
  for i = #drops, 1, -1 do
    local drop = drops[i]
    drop.vy = drop.vy + 620 * dt
    drop.x, drop.y = drop.x + drop.vx * dt, drop.y + drop.vy * dt
    if drop.y >= floor then
      table.remove(drops, i)
      if random:random() < 0.4 then
        splashes[#splashes + 1] = { x = drop.x, y = floor, vx = random:random() * 80 - 40, vy = -40 - random:random() * 50, life = 0.35 }
      end
    end
  end
  for i = #splashes, 1, -1 do
    local s = splashes[i]
    s.vy, s.life = s.vy + 420 * dt, s.life - dt
    s.x, s.y = s.x + s.vx * dt, s.y + s.vy * dt
    if s.life <= 0 then table.remove(splashes, i) end
  end
  if game.celebration > 2 and random:random() < dt * 14 then
    local angle = random:random() * math.pi * 2
    sparks[#sparks + 1] = { x = Game.PLANT_X + math.cos(angle) * 62, y = POT_Y - 160 + math.sin(angle) * 56,
      vx = math.cos(angle) * (12 + random:random() * 30), vy = math.sin(angle) * 20 - 34, life = 1.6, size = 3 + random:random() * 4 }
  end
  for i = #sparks, 1, -1 do
    local s = sparks[i]
    s.life, s.vy = s.life - dt, s.vy + 36 * dt
    s.x, s.y = s.x + s.vx * dt, s.y + s.vy * dt
    if s.life <= 0 then table.remove(sparks, i) end
  end
end

-- A dusk greenhouse in flat shapes, for when the picture is missing.
local sky, wood
local function draw_fallback()
  local g = love.graphics
  local bench = H * 0.6
  sky = sky or shapes.quad({ { 0, 0, theme.rgb("3F6E8C") }, { W, 0, theme.rgb("5C6C94") }, { W, bench, theme.rgb("F0B491") }, { 0, bench, theme.rgb("E9BE93") } })
  wood = wood or shapes.quad({ { 0, bench, theme.rgb("8A472E") }, { W, bench, theme.rgb("9A5233") }, { W, H, theme.rgb("4A1F18") }, { 0, H, theme.rgb("41201A") } })
  g.setColor(1, 1, 1)
  g.draw(sky)
  theme.set(theme.rgb("5D7F8E"))
  g.polygon("fill", 0, 330, 150, 250, 300, 310, 470, 215, 620, 300, W, 240, W, bench, 0, bench)
  theme.set(theme.rgb("2F5F5B"))
  for i = 0, 9 do g.ellipse("fill", i * 98, bench + 4, 84, 58 + (i * 37 % 34)) end
  g.setLineWidth(12)
  theme.set(theme.rgb("3A3A2C"))
  for i = 1, 3 do g.line(W * i / 4, 0, W * i / 4, bench) end
  g.arc("line", "open", W / 2, 330, 440, math.pi, math.pi * 2)
  g.line(0, 215, W, 215)
  for side = 0, 1 do
    for i = 0, 6 do
      g.setColor(0.75, 0.9, 0.8)
      shapes.leaf(side * W, 120 + i * 46, side * math.pi + (side == 0 and -0.5 or 0.5) + i * 0.13 * (1 - 2 * side), 130, 66)
    end
  end
  g.setColor(1, 1, 1)
  g.draw(wood)
  theme.set(theme.rgb("2B120E"), 0.35)
  g.setLineWidth(1.5)
  for i = 1, 5 do g.line(0, bench + i * i * 7, W, bench + i * i * 7) end
end

local shade, cone
local function draw_lamp(level, time)
  local g = love.graphics
  local x = Game.PLANT_X
  shade = shade or shapes.turned({
    { -40, 9, 0.8 }, { -28, 11, 1.1 }, { -24, 22, 1 }, { -8, 52, 1 }, { 4, 62, 1.1 }, { 8, 63, 0.7 },
  }, { 0.80, 0.56, 0.27 })
  theme.set(theme.rgb("2B2116"))
  g.setLineWidth(4)
  g.line(x, -4, x, LAMP_Y - 36)
  theme.set(theme.rgb("FFF1C4"), 0.25 + 0.75 * level)
  g.ellipse("fill", x, LAMP_Y + 8, 58, 8)
  g.setColor(1, 1, 1)
  g.draw(shade, x, LAMP_Y)
  if level > 0 then
    g.setBlendMode("add")
    theme.set(theme.rgb("FFD98A"), 0.55 * level)
    shapes.spot(x, LAMP_Y + 12, 120, 46)
    g.setBlendMode("alpha")
  end
end

local function draw_light(level, time)
  if level <= 0 then return end
  local g = love.graphics
  local x, top, bottom = Game.PLANT_X, LAMP_Y + 10, POT_Y + 14
  if not cone then
    -- Soft at the sides, fading on the way down.
    local WIDE, TALL = 128, 128
    local data = love.image.newImageData(WIDE, TALL)
    data:mapPixel(function(px, py)
      local down = py / (TALL - 1)
      local across = math.abs((px + 0.5) / WIDE * 2 - 1) / (0.30 + 0.62 * down)
      local edge = math.max(0, math.min(1, (1 - across) / 0.45))
      return 1, 0.86, 0.58, edge * edge * (3 - 2 * edge) * (0.46 * (1 - down) ^ 1.3 + 0.05)
    end)
    cone = g.newImage(data)
  end
  g.setBlendMode("add")
  g.setColor(1, 1, 1, level * (0.94 + 0.06 * math.sin(time * 3)))
  g.draw(cone, x - 185, top, 0, 370 / 128, (bottom - top) / 128)
  theme.set(theme.rgb("FFC873"), 0.30 * level)
  shapes.spot(x, bottom - 6, 200, 48)
  g.setBlendMode("alpha")
end

local function draw_thought(x, y, time)
  local g = love.graphics
  for i = 0, 2 do
    local pulse = math.max(0, math.sin(time * 4 - i * 0.8))
    theme.set(theme.rgb("0B2A2B"), 0.55)
    g.circle("fill", x + i * 24 - 24, y - pulse * 7, 9.5)
    theme.set(theme.color.mint, 0.65 + 0.35 * pulse)
    g.circle("fill", x + i * 24 - 24, y - pulse * 7, 7)
  end
end

function scene.draw(game)
  local g = love.graphics
  local time = game.time
  if background then
    local s = math.max(W / background:getWidth(), H / background:getHeight())
    g.setColor(1, 1, 1)
    g.draw(background, W / 2, H / 2, 0, s, s, background:getWidth() / 2, background:getHeight() / 2)
  else
    draw_fallback()
  end
  -- Evening settles in until the lamp is on.
  g.setColor(0.03, 0.10, 0.16, 0.20 * (1 - game.lamp))
  g.rectangle("fill", 0, 0, W, H)

  g.setBlendMode("add")
  for _, mote in ipairs(motes) do
    theme.set(theme.rgb("FFE3A6"), 0.22 + 0.18 * math.sin(time * 1.3 + mote.phase))
    shapes.spot(mote.x + math.sin(time * 0.6 + mote.phase) * 12, mote.y, mote.size * 2, mote.size * 2)
  end
  g.setBlendMode("alpha")

  draw_lamp(game.lamp, time)
  plant.draw(game.sim, Game.PLANT_X, POT_Y, time, math.min(1, game.celebration))
  local mood = game:thinking() and "thinking" or game.speech.mood
  local watering = game.act and game.act.name == "REGAR"
  robot.draw(game.robot, game.robot.x, FEET_Y, mood, time, watering)

  g.setLineWidth(2)
  for _, drop in ipairs(drops) do
    theme.set(theme.rgb("BDEBFF"), 0.92)
    shapes.taper({ drop.x - drop.vx * 0.022, drop.y - drop.vy * 0.022, drop.x, drop.y }, 0.6, drop.size * 1.7)
  end
  for _, s in ipairs(splashes) do
    theme.set(theme.rgb("D6F4FF"), s.life / 0.35 * 0.8)
    g.circle("fill", s.x, s.y, 2)
  end
  draw_light(game.lamp, time)
  g.setBlendMode("add")
  for _, s in ipairs(sparks) do
    theme.set(theme.rgb("D9FF9E"), math.min(0.75, s.life))
    shapes.spot(s.x, s.y, s.size * 2.6, s.size * 2.6)
  end
  g.setBlendMode("alpha")
  if game:thinking() then draw_thought(game.robot.x, 142, time) end
end

return scene
