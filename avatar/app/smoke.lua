-- A fixed play for checking the screen without a person or a model: the same
-- frames every time, real clicks and keys, one PNG per step and an exit code.
local theme = require("app.theme")
local ui = require("app.ui")

local smoke = {}

local DT = 1 / 60
local queue, sent, folder, game = {}, {}, nil, nil
local script, waiting, shot, failed

-- The model's part is written by the script.
function smoke.transport()
  return {
    send = function(message) sent[#sent + 1] = message end,
    poll = function() return table.remove(queue, 1) end,
    cancel = function() end,
    close = function() end,
  }
end

local function advance(seconds)
  for _ = 1, math.floor(seconds / DT + 0.5) do coroutine.yield("step") end
end

local function capture(name)
  shot = name
  coroutine.yield("draw")
end

local function click(id)
  for _, c in ipairs(ui.controls(game)) do
    if c.id == id then
      assert(c.enabled, id .. " está desabilitado")
      local x, y = theme.left + (c.x + c.w / 2) * theme.scale, theme.top + (c.y + c.h / 2) * theme.scale
      love.mousepressed(x, y, 1)
      love.mousereleased(x, y, 1)
      return
    end
  end
  error("não há " .. id .. " na tela")
end

local function type_text(text)
  for _, code in require("utf8").codes(text) do love.textinput(require("utf8").char(code)) end
end

local function answer(text) queue[#queue + 1] = { type = "reply", id = sent[#sent].id, status = "ok", text = text } end

local function until_idle()
  local steps = 0
  while game:busy() do
    advance(DT)
    steps = steps + 1
    assert(steps < 1200, "a ação não terminou")
  end
end

local function play()
  advance(0.6)
  capture("01-acordando")
  queue[#queue + 1] = { type = "unavailable", reason = "model" }
  advance(0.3)
  capture("02-sem-modelo")
  game.brain.state = "loading"
  queue[#queue + 1] = { type = "ready" }
  advance(0.1)

  type_text("Dê água para a sementé")
  love.keypressed("backspace")
  type_text("e")
  assert(game.input.text == "Dê água para a semente", game.input.text)
  capture("03-pedido")
  love.keypressed("return")
  advance(0.8)
  assert(game:thinking() and game.sim.moisture < 0.2)
  capture("04-pensando")
  answer("REGAR\n")
  advance(0.5)
  assert(game.suggestion == "REGAR" and not game:busy(), "a sugestão agiu sozinha")
  capture("05-sugestao")
  click("confirm")
  advance(0.8)
  capture("06-andando")
  advance(2.0)
  assert(game.pouring > 0)
  capture("07-regando")
  until_idle()
  assert(game.sim.moisture > 0.38)

  -- A direct button while the model thinks: its late answer must do nothing.
  type_text("Acenda a luz")
  love.keypressed("return")
  advance(0.2)
  local late = sent[#sent].id
  click("ILUMINAR")
  queue[#queue + 1] = { type = "reply", id = late, status = "ok", text = "REGAR" }
  advance(2.6)
  assert(not game.suggestion and game.act.name == "ILUMINAR", "uma resposta atrasada valeu")
  capture("08-iluminando")
  until_idle()
  click("INSPECIONAR")
  advance(0.6)
  capture("09-inspecao")
  local seconds = 0
  while not game.sim:sprouted() or game.celebration < 3 do
    if not game:busy() then
      if game.sim.moisture < 0.45 then click("REGAR") elseif game.sim.light < 0.45 then click("ILUMINAR") end
    end
    advance(0.5)
    seconds = seconds + 0.5
    assert(seconds < 120, "a semente não brotou")
  end
  advance(0.6)
  capture("10-brotou")
  while game.sim.growth < 1 or game.celebration < 3 do
    if not game:busy() then
      if game.sim.moisture < 0.45 then click("REGAR") elseif game.sim.light < 0.45 then click("ILUMINAR") end
    end
    advance(0.5)
    seconds = seconds + 0.5
    assert(seconds < 240, "a planta não cresceu")
  end
  advance(0.6)
  capture("11-planta")
  click("restart")
  advance(0.2)
  assert(game.sim.growth == 0 and not game:busy())
  capture("12-recomeco")
  love.window.updateMode(900, 760)
  love.resize(love.graphics.getDimensions())
  coroutine.yield("frame")
  capture("13-janela-estreita")
end

-- The real worker, library and model, in real time.
local function play_model()
  local started = love.timer.getTime()
  local function wait_for(what, ready)
    while not ready() do
      assert(love.timer.getTime() - started < 120, "demorou: " .. what)
      assert(game.brain.state ~= "unavailable", tostring(game.brain.detail))
      coroutine.yield("frame")
    end
    print(("smoke: %s em %.1f s"):format(what, love.timer.getTime() - started))
    started = love.timer.getTime()
  end
  wait_for("modelo pronto", function() return game.brain.state == "ready" end)
  type_text("Regue a semente, por favor")
  love.keypressed("return")
  assert(game:thinking())
  wait_for("resposta", function() return not game:thinking() end)
  assert(game.suggestion == "REGAR", game.speech.text)
  capture("modelo-sugestao")
  click("confirm")
  until_idle()
  assert(game.sim.moisture > 0.38)
  -- A direct action drops the request the model is really working on.
  type_text("Regue a semente, por favor")
  love.keypressed("return")
  click("ILUMINAR")
  assert(not game:thinking())
  type_text("Quem ganhou a Copa de 2002?")
  love.keypressed("return")
  wait_for("resposta depois de um cancelamento", function() return not game:thinking() end)
  assert(not game.suggestion and game.act.name == "ILUMINAR", game.speech.text)
end

function smoke.start(the_game, path, real)
  game, folder = the_game, path
  script = coroutine.create(real and play_model or play)
end

local function finish(problem)
  if problem then io.stderr:write("smoke: ", tostring(problem), "\n") end
  failed = problem ~= nil
  love.event.quit(failed and 1 or 0)
  script = nil
end

-- Runs simulated frames until the script wants a picture.
function smoke.update(step)
  if not script or waiting then return end
  while true do
    local ok, want = coroutine.resume(script)
    if not ok then return finish(want) end
    if coroutine.status(script) == "dead" then
      print("smoke: ok")
      return finish()
    end
    if want == "draw" then return end
    step(DT)
    if want == "frame" then return end
  end
end

function smoke.draw()
  if not shot or waiting then return end
  local name = shot
  waiting, shot = true, nil
  love.graphics.captureScreenshot(function(image)
    local file, why = io.open(folder .. "/" .. name .. ".png", "wb")
    if not file then return finish(why) end
    file:write(image:encode("png"):getString())
    file:close()
    waiting = false
  end)
end

return smoke
