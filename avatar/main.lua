-- Estufa do Pingo. See docs/AVATAR.md.
--   love avatar                    the game
--   love avatar --test             the rules' tests, without a window
--   love avatar --smoke FOLDER     a fixed play, one PNG per step, then exits
--                                  (add --model to play a short one with the real model)
local options = {}

local function parse(args)
  local i = 1
  while args[i] do
    if args[i] == "--test" then
      options.test = true
    elseif args[i] == "--model" then
      options.model = true
    elseif args[i] == "--smoke" then
      i = i + 1
      options.smoke = args[i]
      if not options.smoke then error("--smoke precisa de uma pasta") end
    end
    i = i + 1
  end
end

local game, ui, scene, theme, transport, smoke

local function activate(id)
  if id == "send" then
    game:submit()
  elseif id == "cancel" then
    game:cancel()
  elseif id == "confirm" then
    game:confirm()
  elseif id == "dismiss" then
    game:dismiss()
  elseif id == "restart" then
    game:restart()
    scene.reset()
  else
    game:choose(id)
  end
end

function love.load(args)
  parse(args)
  if options.test then
    love.event.quit(require("tests.run")())
    return
  end
  local Brain, Game = require("app.brain"), require("app.game")
  theme, ui, scene = require("app.theme"), require("app.ui"), require("app.scene")
  local channel
  if options.smoke then
    smoke = require("app.smoke")
  end
  if smoke and not options.model then
    channel = smoke.transport()
  else
    transport = require("app.native_transport")
    channel = transport.open()
  end
  scene.load(options.smoke and 7 or os.time())
  theme.resize(love.graphics.getDimensions())
  love.keyboard.setKeyRepeat(true)
  love.keyboard.setTextInput(true)
  game = Game.new(Brain.new(channel))
  if smoke then smoke.start(game, options.smoke, options.model) end
end

local function step(dt)
  game:update(dt)
  scene.update(game, dt)
  ui.update(game)
end

function love.update(dt)
  if not game then return end
  if smoke then return smoke.update(step) end
  local mx, my = theme.to_design(love.mouse.getPosition())
  local control = ui.at(game, mx, my)
  ui.hover = love.window.hasMouseFocus() and control and control.enabled and control.id or nil
  love.mouse.setCursor(love.mouse.getSystemCursor(ui.hover and "hand" or ui.in_field(mx, my) and "ibeam" or "arrow"))
  step(math.min(dt, 0.1))
end

function love.draw()
  if not game then return end
  ui.draw(game)
  if smoke then smoke.draw() end
end

function love.resize(width, height)
  if theme then theme.resize(width, height) end
end

function love.mousepressed(x, y, button)
  if not game or button ~= 1 then return end
  x, y = theme.to_design(x, y)
  local control = ui.at(game, x, y)
  ui.pressed = control and control.enabled and control.id or nil
  if not control and ui.in_field(x, y) then ui.focus = nil end
end

-- A click counts when it is released over the control where it began.
function love.mousereleased(x, y, button)
  if not game or button ~= 1 then return end
  local pressed = ui.pressed
  ui.pressed = nil
  local control = ui.at(game, theme.to_design(x, y))
  if pressed and control and control.enabled and control.id == pressed then
    ui.focus = nil
    activate(pressed)
  end
end

function love.textinput(text)
  if not game or ui.focus or game:thinking() then return end
  game.input:insert(text)
end

function love.keypressed(key, _, repeated)
  if not game then return end
  local command = love.keyboard.isDown("lgui", "rgui", "lctrl", "rctrl")
  if key == "tab" then
    ui.next_focus(game, love.keyboard.isDown("lshift", "rshift"))
  elseif key == "escape" then
    game:cancel()
  elseif key == "return" or key == "kpenter" or (key == "space" and ui.focus) then
    if repeated then return end
    if ui.focus then activate(ui.focus) else game:submit() end
  elseif ui.focus or game:thinking() then
    return
  elseif key == "backspace" then
    game.input:backspace()
  elseif key == "delete" then
    game.input:delete()
  elseif key == "left" then
    game.input:left()
  elseif key == "right" then
    game.input:right()
  elseif key == "home" then
    game.input:home()
  elseif key == "end" then
    game.input:finish()
  elseif key == "v" and command then
    game.input:insert(love.system.getClipboardText())
  end
end

function love.threaderror(_, message)
  if not game then return end
  game.brain.state, game.brain.reason, game.brain.detail = "unavailable", "crash", message
  game.brain:cancel()
end

function love.quit()
  if not game then return end
  -- The window goes first: the model may take a moment to stop.
  if not smoke then love.window.close() end
  local brain = game.brain
  game = nil
  brain:close()
end
