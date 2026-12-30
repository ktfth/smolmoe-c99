-- The screen around the greenhouse, in 1280 x 800 design units. ui.controls()
-- lists what can be clicked now; drawing, the mouse, Tab and the smoke test all
-- read that one list.
local theme = require("app.theme")
local shapes = require("app.shapes")
local scene = require("app.scene")
local robot = require("app.robot")
local Simulation = require("app.simulation")

local ui = { focus = nil, hover = nil, pressed = nil }

local FRAME = { x = 32, y = 88, w = scene.WIDTH, h = scene.HEIGHT }
local PANEL = { x = 912, y = 88, w = 336, h = 640 }
local INNER_X, INNER_W = PANEL.x + 20, PANEL.w - 40
local SPEECH = { x = INNER_X, y = 312, w = INNER_W, h = 166 }
local FIELD = { x = INNER_X, y = 516, w = INNER_W, h = 46 }
local C = theme.color

function ui.controls(game)
  local list = {}
  local function add(id, label, x, y, w, h, style, enabled)
    list[#list + 1] = { id = id, label = label, x = x, y = y, w = w, h = h, style = style, enabled = enabled ~= false }
  end
  if game.suggestion then
    local half = (SPEECH.w - 42) / 2
    add("confirm", game.suggestion == "REGAR" and "Sim, regar" or "Sim, iluminar", SPEECH.x + 16, SPEECH.y + SPEECH.h - 54, half, 40,
      "primary", not game:busy())
    add("dismiss", "Agora não", SPEECH.x + 26 + half, SPEECH.y + SPEECH.h - 54, half, 40, "quiet")
  end
  if game:thinking() then
    add("cancel", "Cancelar", FIELD.x + FIELD.w - 88, FIELD.y + 5, 83, FIELD.h - 10, "quiet")
  else
    add("send", "Enviar", FIELD.x + FIELD.w - 74, FIELD.y + 5, 69, FIELD.h - 10, "primary",
      game.brain.state == "ready" and game.input:trimmed() ~= "")
  end
  local half, y = (INNER_W - 10) / 2, 606
  local acting = game:busy() and game.act.name
  add("REGAR", acting == "REGAR" and "Regando…" or "Regar", INNER_X, y, half, 46, "action", not game:busy())
  add("ILUMINAR", acting == "ILUMINAR" and "Iluminando…" or "Iluminar", INNER_X + half + 10, y, half, 46, "action", not game:busy())
  add("INSPECIONAR", "Inspecionar", INNER_X, y + 56, half, 46, "action")
  add("AJUDA", "Ajuda", INNER_X + half + 10, y + 56, half, 46, "action")
  add("restart", "Recomeçar", PANEL.x + PANEL.w - 124, 741, 124, 38, "quiet")
  return list
end

function ui.at(game, x, y)
  for _, c in ipairs(ui.controls(game)) do
    if x >= c.x and x < c.x + c.w and y >= c.y and y < c.y + c.h then return c end
  end
end

function ui.in_field(x, y)
  return x >= FIELD.x and x < FIELD.x + FIELD.w and y >= FIELD.y and y < FIELD.y + FIELD.h
end

-- Tab order: the text field (nil), then every enabled control.
function ui.next_focus(game, back)
  local ids, at = { false }, 1
  for _, c in ipairs(ui.controls(game)) do
    if c.enabled then
      ids[#ids + 1] = c.id
      if c.id == ui.focus then at = #ids end
    end
  end
  ui.focus = ids[(at - 1 + (back and -1 or 1)) % #ids + 1] or nil
end

-- A control that went away or was disabled gives the focus back to the field.
function ui.update(game)
  if not ui.focus then return end
  for _, c in ipairs(ui.controls(game)) do
    if c.id == ui.focus and c.enabled then return end
  end
  ui.focus = nil
end

local icons = {}
function icons.REGAR(x, y)
  theme.set(C.water)
  love.graphics.circle("fill", x, y + 3, 6.5)
  love.graphics.polygon("fill", x - 5.9, y + 0.4, x, y - 10, x + 5.9, y + 0.4)
end
function icons.ILUMINAR(x, y)
  theme.set(C.amber)
  love.graphics.circle("fill", x, y, 5)
  love.graphics.setLineWidth(2)
  for i = 0, 7 do
    local a = i * math.pi / 4
    love.graphics.line(x + math.cos(a) * 7.5, y + math.sin(a) * 7.5, x + math.cos(a) * 10.5, y + math.sin(a) * 10.5)
  end
end
function icons.INSPECIONAR(x, y)
  theme.set(C.mint)
  love.graphics.setLineWidth(2.4)
  love.graphics.circle("line", x - 1.5, y - 1.5, 6)
  love.graphics.line(x + 3, y + 3, x + 8.5, y + 8.5)
end
function icons.AJUDA(x, y)
  theme.set(C.cream)
  love.graphics.setLineWidth(2)
  love.graphics.circle("line", x, y, 9)
  theme.text("?", x - 9, y - 9, "body", 14, C.cream, 18, "center")
end

local function draw_control(c)
  local g = love.graphics
  local hot = c.enabled and ui.hover == c.id
  local down = hot and ui.pressed == c.id
  local y = c.y + (down and 1 or 0)
  local fill, ink = C.raised, C.cream
  if c.style == "primary" then
    fill, ink = hot and C.mint_hover or C.mint, C.mint_dark
    if not c.enabled then fill, ink = C.raised, C.soft end
  elseif hot then
    fill = C.hover
  end
  -- On the cream card, a quiet button is written in dark ink.
  local on_card = c.id == "dismiss"
  if on_card then fill, ink = theme.rgb("E9DDC2"), C.mint_dark end
  local alpha = c.enabled and 1 or 0.55
  if c.style ~= "quiet" or hot then
    theme.set(fill, alpha)
    g.rectangle("fill", c.x, y, c.w, c.h, 11)
  end
  if c.style ~= "primary" then
    theme.set(C.line, alpha)
    g.setLineWidth(1.4)
    g.rectangle("line", c.x, y, c.w, c.h, 11)
  end
  if ui.focus == c.id then
    theme.set((on_card or c.id == "confirm") and C.mint_dark or C.cream)
    g.setLineWidth(2)
    g.rectangle("line", c.x - 3, y - 3, c.w + 6, c.h + 6, 13)
  end
  local size = 16
  local top = y + (c.h - theme.text_height("body", size)) / 2
  local icon = icons[c.id]
  if icon then
    love.graphics.push()
    icon(c.x + 24, y + c.h / 2)
    love.graphics.pop()
    theme.text(c.label, c.x + 42, top, "body", size, ink, nil, nil, alpha)
  else
    theme.text(c.label, c.x, top, "body", size, ink, c.w, "center", alpha)
  end
end

local function draw_meter(y, name, value, label, state, good, color)
  local g = love.graphics
  theme.text(name, INNER_X, y, "body", 15, C.soft)
  local ink = state == "good" and C.mint or C.amber
  theme.text(label .. "  " .. math.floor(value * 100 + 0.5) .. "%", INNER_X, y, "body", 15, ink, INNER_W, "right")
  local top = y + 23
  theme.set(C.field)
  g.rectangle("fill", INNER_X, top, INNER_W, 10, 5)
  -- The band the seed likes.
  theme.set(C.mint, 0.20)
  g.rectangle("fill", INNER_X + INNER_W * good[1], top, INNER_W * (good[2] - good[1]), 10)
  theme.set(color)
  g.rectangle("fill", INNER_X, top, math.max(10, INNER_W * value), 10, 5)
end

local function draw_status(game)
  local g = love.graphics
  theme.text("Missão", INNER_X, 104, "heading", 20, C.cream)
  theme.text(game:mission(), INNER_X, 134, "body", 16, C.soft, INNER_W)

  theme.text("Crescimento", INNER_X, 166, "body", 15, C.soft)
  theme.text(game.sim:stage(), INNER_X, 166, "body", 15, C.cream, INNER_W, "right")
  local top = 190
  theme.set(C.field)
  g.rectangle("fill", INNER_X, top, INNER_W, 8, 4)
  if game.sim.growth > 0 then
    theme.set(C.mint)
    g.rectangle("fill", INNER_X, top, math.max(8, INNER_W * game.sim.growth), 8, 4)
  end
  local mark = INNER_X + INNER_W * Simulation.SPROUT
  theme.set(game.sim:sprouted() and C.mint or C.line)
  g.circle("fill", mark, top + 4, 7)
  theme.set(C.panel)
  g.circle("fill", mark, top + 4, 3)

  draw_meter(214, "Umidade", game.sim.moisture, game.sim:moisture_label(), game.sim:moisture_state(), Simulation.GOOD_MOISTURE, C.water)
  draw_meter(260, "Luz", game.sim.light, game.sim:light_label(), game.sim:light_state(), Simulation.GOOD_LIGHT, C.amber)
end

local function draw_speech(game)
  local g = love.graphics
  theme.set(C.cream)
  g.rectangle("fill", SPEECH.x, SPEECH.y, SPEECH.w, SPEECH.h, 16)
  -- The tail points at the greenhouse.
  g.polygon("fill", SPEECH.x + 1, SPEECH.y + 30, SPEECH.x - 13, SPEECH.y + 42, SPEECH.x + 1, SPEECH.y + 54)
  robot.portrait(SPEECH.x + 36, SPEECH.y + 32, 20)
  theme.text("Pingo", SPEECH.x + 66, SPEECH.y + 20, "heading", 18, C.mint_dark)
  -- Whole words arrive at once; the text never moves while it appears.
  local alpha = math.min(1, 0.25 + game.speech.age * 5)
  theme.text(game.speech.text, SPEECH.x + 16, SPEECH.y + 62, "body", 16, theme.rgb("23423D"), SPEECH.w - 32, "left", alpha)
end

local function draw_field(game)
  local g = love.graphics
  theme.text("Peça ao Pingo", INNER_X, FIELD.y - 25, "body", 15, C.soft)
  local active = ui.focus == nil
  theme.set(C.field)
  g.rectangle("fill", FIELD.x, FIELD.y, FIELD.w, FIELD.h, 12)
  theme.set(active and C.mint or C.line)
  g.setLineWidth(1.6)
  g.rectangle("line", FIELD.x, FIELD.y, FIELD.w, FIELD.h, 12)

  local size, x = 16, FIELD.x + 13
  local room = FIELD.w - 13 - (game:thinking() and 96 or 82)
  local y = FIELD.y + (FIELD.h - theme.text_height("body", size)) / 2
  if game.input.text == "" and not game:thinking() then
    theme.text("Ex.: a terra está seca?", x + 2, y, "body", size, C.soft, nil, nil, 0.75)
  end
  local caret = theme.text_width(game.input:before(), "body", size)
  local shift = math.max(0, caret - room + 4)
  local sx, sy = g.transformPoint(x - 2, FIELD.y)
  local ex, ey = g.transformPoint(x + room, FIELD.y + FIELD.h)
  g.setScissor(sx, sy, ex - sx, ey - sy)
  theme.text(game:thinking() and "Pensando…" or game.input.text, x - (game:thinking() and 0 or shift), y, "body", size,
    game:thinking() and C.soft or C.cream)
  if active and not game:thinking() and game.time % 1.06 < 0.6 then
    theme.set(C.mint)
    g.rectangle("fill", x + caret - shift, y + 1, 1.8, theme.text_height("body", size) - 2)
  end
  g.setScissor()
end

local function model_status(game)
  local brain = game.brain
  if brain.state == "ready" then
    return game:thinking() and "Pensando…" or "Pingo entende o que você escreve", C.mint
  elseif brain.state == "loading" then
    return ({ "Conferindo o modelo…", "Lendo o manual do Pingo…" })[brain:stage()] or "Acordando o Pingo…", C.amber
  end
  local why = {
    model = "Modelo não encontrado: use os botões", library = "Falta compilar (make avatar): use os botões",
  }
  if brain.reason == "model" and brain.detail and brain.detail:find("não", 1, true) then
    return "O modelo não abriu: use os botões", C.coral
  end
  return why[brain.reason] or "Modelo indisponível: use os botões", C.coral
end
ui.model_status = model_status

local function draw_header(game)
  local g = love.graphics
  theme.text("Estufa do Pingo", FRAME.x, 26, "display", 36, C.cream)
  local text, color = model_status(game)
  local width = theme.text_width(text, "body", 15)
  local right = PANEL.x + PANEL.w
  theme.text(text, right - width, 41, "body", 15, C.soft)
  theme.set(color, game.brain.state == "loading" and 0.55 + 0.45 * math.sin(game.time * 5) or 1)
  g.circle("fill", right - width - 15, 50, 5)
end

-- The scene's frame: corners in the background colour, then two brass lines.
local corner
local function draw_frame()
  local g = love.graphics
  local r = 22
  if not corner then
    corner = { 0, 0 }
    for i = 0, 12 do
      local a = math.pi + i / 12 * math.pi / 2
      corner[#corner + 1], corner[#corner + 2] = r + math.cos(a) * r, r + math.sin(a) * r
    end
  end
  theme.set(C.back)
  for i = 0, 3 do
    g.push()
    g.translate(FRAME.x + (i % 2 == 1 and FRAME.w or 0), FRAME.y + (i > 1 and FRAME.h or 0))
    g.scale(i % 2 == 1 and -1 or 1, i > 1 and -1 or 1)
    for k = 3, #corner - 3, 2 do g.polygon("fill", -1, -1, corner[k], corner[k + 1], corner[k + 2], corner[k + 3]) end
    g.pop()
  end
  theme.set(C.brass)
  g.setLineWidth(4)
  g.rectangle("line", FRAME.x, FRAME.y, FRAME.w, FRAME.h, r)
  theme.set(theme.rgb("F1D59A"), 0.55)
  g.setLineWidth(1.2)
  g.rectangle("line", FRAME.x + 5, FRAME.y + 5, FRAME.w - 10, FRAME.h - 10, r - 4)
end

function ui.draw(game)
  local g = love.graphics
  g.clear(C.back[1], C.back[2], C.back[3])
  g.push()
  g.translate(theme.left, theme.top)
  g.scale(theme.scale)
  draw_header(game)

  g.setScissor(theme.left + FRAME.x * theme.scale, theme.top + FRAME.y * theme.scale, FRAME.w * theme.scale, FRAME.h * theme.scale)
  g.push()
  g.translate(FRAME.x, FRAME.y)
  scene.draw(game)
  g.pop()
  g.setScissor()
  draw_frame()

  theme.set(C.panel)
  g.rectangle("fill", PANEL.x, PANEL.y, PANEL.w, PANEL.h, 22)
  draw_status(game)
  draw_speech(game)
  draw_field(game)
  theme.text("Ou escolha uma ação", INNER_X, 580, "body", 15, C.soft)
  theme.text("Enter envia   ·   Tab muda o foco   ·   Esc cancela", FRAME.x, 751, "body", 14, C.soft)
  for _, control in ipairs(ui.controls(game)) do draw_control(control) end
  g.pop()
end

return ui
