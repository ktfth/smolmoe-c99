function love.conf(t)
  local headless = false
  for _, value in ipairs(arg or {}) do
    if value == "--test" then headless = true end
  end
  t.identity = "estufa-do-pingo"
  t.version = "11.5"
  t.modules.joystick = false
  t.modules.physics = false
  t.modules.video = false
  t.modules.audio = false
  t.modules.sound = false
  if headless then
    t.window = nil
    t.modules.window = false
    t.modules.graphics = false
    return
  end
  t.window.title = "Estufa do Pingo"
  t.window.width = 1280
  t.window.height = 800
  t.window.minwidth = 800
  t.window.minheight = 500
  t.window.resizable = true
  t.window.highdpi = true
  t.window.usedpiscale = true
  t.window.msaa = 4
  t.window.vsync = 1
end
