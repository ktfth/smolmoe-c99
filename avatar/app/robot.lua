-- Pingo: assets/pingo.png cut into a body and one forearm that can lift, or a
-- robot drawn in code while the picture is missing.
local shapes = require("app.shapes")
local theme = require("app.theme")

local robot = {}

local HEIGHT = 322           -- on the bench, in scene units
-- Pixels of the 1199 x 1312 picture.
local TOP, FEET, MIDDLE = 22, 1287, 572
local ELBOW_X, ELBOW_Y = 375, 823
local HAND_X, HAND_Y = 326, 1005
local EYES = { { 441, 518 }, { 643, 518 } }
local BLANK_X, BLANK_Y = 52, 78
local SCREEN = theme.rgb("16383B")
local EYE = theme.rgb("B4F27A")
-- The forearm's outline, from the sleeve's hem down.
local FOREARM = {
  335, 795, 355, 805, 380, 818, 396, 837, 399, 849, 388, 857, 384, 883, 382.5, 903, 380, 943, 376, 967, 378, 990, 377, 1023,
  363, 1043, 357, 1062, 255, 1062, 255, 890, 317, 835,
}

local body, forearm, blanks

local function inside(x, y)
  local hit, count = false, #FOREARM
  local jx, jy = FOREARM[count - 1], FOREARM[count]
  for i = 1, count, 2 do
    local ix, iy = FOREARM[i], FOREARM[i + 1]
    if (iy > y) ~= (jy > y) and x < (jx - ix) * (y - iy) / (jy - iy) + ix then hit = not hit end
    jx, jy = ix, iy
  end
  return hit
end

function robot.load()
  local ok, data = pcall(love.image.newImageData, "assets/pingo.png")
  if not ok then return false end
  if data:getWidth() ~= 1199 or data:getHeight() ~= 1312 then
    -- Another picture: used whole, without the moving arm.
    body = love.graphics.newImage(data, { mipmaps = true })
    robot.plain = true
    return true
  end
  local arm = love.image.newImageData(150, 290)
  for y = 0, 289 do
    for x = 0, 149 do
      if inside(x + 250.5, y + 785.5) then
        arm:setPixel(x, y, data:getPixel(x + 250, y + 785))
        data:setPixel(x + 250, y + 785, 0, 0, 0, 0)
      end
    end
  end
  -- The screen without each eye, blended across from its sides, for other looks.
  blanks = {}
  for i, eye in ipairs(EYES) do
    local blank = love.image.newImageData(2 * BLANK_X, 2 * BLANK_Y)
    local left, top = eye[1] - BLANK_X, eye[2] - BLANK_Y
    for y = 0, 2 * BLANK_Y - 1 do
      local r0, g0, b0 = data:getPixel(left, top + y)
      local r1, g1, b1 = data:getPixel(left + 2 * BLANK_X - 1, top + y)
      for x = 0, 2 * BLANK_X - 1 do
        local t = x / (2 * BLANK_X - 1)
        blank:setPixel(x, y, r0 + (r1 - r0) * t, g0 + (g1 - g0) * t, b0 + (b1 - b0) * t, 1)
      end
    end
    blanks[i] = love.graphics.newImage(blank)
  end
  body = love.graphics.newImage(data, { mipmaps = true })
  forearm = love.graphics.newImage(arm, { mipmaps = true })
  return true
end

local can
local function draw_can(tilt, alpha)
  local g = love.graphics
  local brass = { 0.86, 0.62, 0.30 }
  can = can or {
    body = shapes.turned({ { -24, 25, 1.1 }, { -21, 27, 1.15 }, { -18, 26, 0.85 }, { 14, 30, 0.95 }, { 18, 31, 1.15 }, { 22, 30, 0.7 } },
      { 0.36, 0.62, 0.56 }),
    rose = shapes.turned({ { -5, 7, 1.1 }, { 3, 12, 1 }, { 7, 12, 0.8 } }, brass),
  }
  g.push()
  g.rotate(tilt)
  g.translate(18, 30)
  theme.set(theme.rgb("4B3418"), alpha)
  shapes.taper(shapes.bezier(-22, -18, -34, -46, 20, -58, 22, -20), 8, 8)
  theme.set(theme.rgb("D9A95A"), alpha)
  shapes.taper(shapes.bezier(-22, -18, -34, -46, 20, -58, 22, -20), 5, 5)
  theme.set(theme.rgb("234B46"), alpha)
  shapes.taper({ 22, 10, 48, -18, 72, -50 }, 13, 8)
  theme.set(theme.rgb("6FAE9C"), alpha)
  shapes.taper({ 22, 7, 48, -20, 71, -51 }, 6, 4)
  g.setColor(1, 1, 1, alpha)
  g.draw(can.body, 0, 0)
  g.draw(can.rose, 75, -53, math.rad(48))
  g.pop()
end

local HAPPY = {}
for i, eye in ipairs(EYES) do
  HAPPY[i] = {}
  for k = 0, 20 do
    local a = math.pi * (1.08 + 0.84 * k / 20)
    HAPPY[i][k * 2 + 1], HAPPY[i][k * 2 + 2] = eye[1] + math.cos(a) * 34, eye[2] + 20 + math.sin(a) * 34
  end
end

local function draw_eyes(mood, time)
  local g = love.graphics
  local blink = (time % 4.3) < 0.13 or ((time + 1.1) % 9.7) < 0.12
  if not blink and mood ~= "happy" and mood ~= "thinking" then return end
  for i, eye in ipairs(EYES) do
    if blanks then
      g.setColor(1, 1, 1)
      g.draw(blanks[i], eye[1] - BLANK_X, eye[2] - BLANK_Y)
    else
      theme.set(SCREEN)
      g.ellipse("fill", eye[1], eye[2], 62, 90)
    end
    theme.set(EYE, 0.35)
    if blink then
      g.setLineWidth(22)
      g.line(eye[1] - 26, eye[2], eye[1] + 26, eye[2])
      theme.set(EYE)
      g.setLineWidth(11)
      g.line(eye[1] - 26, eye[2], eye[1] + 26, eye[2])
    elseif mood == "happy" then
      shapes.taper(HAPPY[i], 25, 25)
      theme.set(EYE)
      shapes.taper(HAPPY[i], 14, 14)
    else
      local look = math.sin(time * 1.7) * 10
      shapes.spot(eye[1] + look, eye[2] - 14, 48, 62)
      theme.set(EYE)
      g.ellipse("fill", eye[1] + look, eye[2] - 14, 25, 38)
    end
  end
end

local function draw_picture(state, mood, time, arm_angle)
  local g = love.graphics
  g.setColor(1, 1, 1)
  if robot.plain then
    local s = (FEET - TOP) / body:getHeight()
    g.draw(body, MIDDLE, FEET, 0, s, s, body:getWidth() / 2, body:getHeight())
    return
  end
  g.push()
  g.translate(ELBOW_X, ELBOW_Y)
  g.rotate(arm_angle)
  g.draw(forearm, 250 - ELBOW_X, 785 - ELBOW_Y)
  g.pop()
  g.draw(body, 0, 0)
  draw_eyes(mood, time)
end

-- The same proportions, so the arm, can and eyes keep their places.
local solids
local function draw_fallback(state, mood, time, arm_angle)
  local g = love.graphics
  local cream, green, brass = { 0.98, 0.92, 0.78 }, { 0.40, 0.52, 0.38 }, { 0.86, 0.62, 0.30 }
  solids = solids or {
    torso = shapes.turned({ { 700, 120, 0.8 }, { 730, 165, 1 }, { 960, 190, 0.95 }, { 1030, 180, 0.7 } }, green),
    boot = shapes.turned({ { 1040, 52, 0.7 }, { 1160, 60, 1 }, { 1175, 88, 1 }, { 1240, 94, 0.9 }, { 1242, 97, 0.5 }, { 1287, 95, 0.45 } }, cream),
    arm = shapes.turned({ { 0, 28, 0.6 }, { 30, 34, 1 }, { 130, 50, 1 }, { 134, 46, 0.5 }, { 200, 50, 0.55 }, { 236, 26, 0.45 } }, cream),
    cap = shapes.turned({ { 175, 40, 1.1 }, { 210, 48, 1 }, { 214, 72, 1.1 }, { 245, 76, 0.8 } }, brass),
  }
  g.push()
  g.translate(ELBOW_X, ELBOW_Y - 40)
  g.rotate(arm_angle + math.rad(12))
  g.setColor(1, 1, 1)
  g.draw(solids.arm)
  g.pop()
  g.draw(solids.boot, MIDDLE - 118, 0)
  g.draw(solids.boot, MIDDLE + 118, 0)
  g.draw(solids.arm, MIDDLE + 200, 770, -0.2)
  g.draw(solids.torso, MIDDLE, 0)
  g.draw(solids.cap, MIDDLE + 22, 0)
  theme.set(theme.rgb("8F9E72"))
  shapes.taper({ MIDDLE + 22, 180, MIDDLE + 26, 130, MIDDLE + 50, 110 }, 22, 16)
  g.setColor(1, 1, 1)
  shapes.leaf(MIDDLE + 48, 112, -0.35, 215, 130)
  theme.set(theme.rgb("BFA983"))
  g.rectangle("fill", 288, 240, 590, 462, 120)
  theme.set(theme.rgb("F6E8CB"))
  g.rectangle("fill", 288, 234, 566, 452, 116)
  theme.set(theme.rgb("B98A45"))
  g.rectangle("fill", 326, 326, 428, 330, 96)
  theme.set(SCREEN)
  g.rectangle("fill", 342, 342, 396, 298, 84)
  g.setColor(1, 1, 1, 0.12)
  shapes.spot(430, 400, 110, 60)
  for _, eye in ipairs(EYES) do
    theme.set(EYE, 0.3)
    shapes.spot(eye[1], eye[2], 62, 88)
    theme.set(EYE)
    g.ellipse("fill", eye[1], eye[2], 28, 52)
  end
  draw_eyes(mood, time)
end

-- The hand and the can's tilt, relative to the feet and facing right.
local function reach(state)
  local ease = state.arm * state.arm * (3 - 2 * state.arm)
  local angle = ease * math.rad(126)
  local s = HEIGHT / (FEET - TOP)
  local hx, hy = HAND_X - ELBOW_X, HAND_Y - ELBOW_Y
  local x = hx * math.cos(angle) - hy * math.sin(angle) + ELBOW_X
  local y = hx * math.sin(angle) + hy * math.cos(angle) + ELBOW_Y
  return angle, -(x - MIDDLE) * s, (y - FEET) * s, ease * 0.36
end

local function lean_of(state) return state.lean * 0.07 + state.arm * 0.035 end

-- Where water leaves the can while Pingo stands at (x, y). Needs no drawing.
function robot.spout(state, x, y)
  local _, hand_x, hand_y, tilt = reach(state)
  return love.math.newTransform(x, y, 0, state.facing, 1):rotate(lean_of(state)):translate(hand_x, hand_y):rotate(tilt)
    :transformPoint(18 + 80, 30 - 58)
end

-- Draws Pingo with his feet at (x, y).
function robot.draw(state, x, y, mood, time, holding)
  local g = love.graphics
  local s = HEIGHT / (FEET - TOP)
  local step = state.walking and state.stride * 9 or 0
  local hop = state.walking and math.abs(math.sin(step)) * 7 or 0
  local rock = state.walking and math.sin(step) * 0.045 or 0
  local breath = state.walking and 0 or math.sin(time * 2.1) * 0.006
  local angle, hand_x, hand_y, tilt = reach(state)

  g.setColor(0.10, 0.02, 0.02, 0.55 - hop * 0.02)
  shapes.spot(x, y - 3, 112 - hop, 21)

  g.push()
  g.translate(x, y - hop)
  g.scale(state.facing, 1)
  g.rotate(rock + lean_of(state))
  g.scale(1 - breath * 0.6, 1 + breath)
  g.push()
  g.scale(-s, s) -- the picture looks to the left
  g.translate(-MIDDLE, -FEET)
  local picture = body and draw_picture or draw_fallback
  picture(state, mood, time, angle)
  g.pop()
  if holding then
    g.translate(hand_x, hand_y)
    draw_can(tilt, 1)
  end
  g.pop()
end

-- Pingo's face for the speech card, inside a circle of radius r.
function robot.portrait(x, y, r)
  local g = love.graphics
  theme.set(theme.color.raised)
  g.circle("fill", x, y, r)
  local s = r * 1.62 / 600
  g.push()
  g.translate(x, y)
  g.scale(-s, s)
  g.translate(-585, -430)
  if body and not robot.plain then
    robot.head = robot.head or love.graphics.newQuad(270, 15, 640, 692, 1199, 1312)
    g.setColor(1, 1, 1)
    g.draw(body, robot.head, 270, 15)
  else
    theme.set(theme.rgb("F6E8CB"))
    g.rectangle("fill", 288, 234, 566, 452, 116)
    theme.set(SCREEN)
    g.rectangle("fill", 342, 342, 396, 298, 84)
    theme.set(EYE)
    for _, eye in ipairs(EYES) do g.ellipse("fill", eye[1], eye[2], 28, 52) end
  end
  g.pop()
end

return robot
