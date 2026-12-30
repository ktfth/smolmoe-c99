-- The rules without a window or a model: love avatar --test
local actions = require("app.actions")
local manual = require("app.manual")
local Brain = require("app.brain")
local Game = require("app.game")
local Simulation = require("app.simulation")
local TextInput = require("app.text_input")

local tests = {}

local function equal(got, want, what)
  if got ~= want then error((what or "valor") .. ": esperado " .. tostring(want) .. ", veio " .. tostring(got), 2) end
end

-- A model whose events the test writes.
local function fake()
  local t = { events = {}, sent = {}, cancelled = {} }
  t.send = function(m) t.sent[#t.sent + 1] = m end
  t.poll = function() return table.remove(t.events, 1) end
  t.cancel = function(id) t.cancelled[#t.cancelled + 1] = id end
  t.close = function() t.closed = true end
  function t:reply(text, id, status)
    t.events[#t.events + 1] = { type = "reply", id = id or t.sent[#t.sent].id, status = status or "ok", text = text }
  end
  return t
end

local function ready_game()
  local t = fake()
  t.events[1] = { type = "ready" }
  local game = Game.new(Brain.new(t))
  game:update(0)
  return game, t
end

local function run(game, seconds)
  for _ = 1, math.floor(seconds * 60 + 0.5) do game:update(1 / 60) end
end

local function ask(game, text)
  game.input:clear()
  game.input:insert(text)
  return game:submit()
end

tests["só as quatro palavras exatas valem"] = function()
  for _, name in ipairs(actions.names) do
    equal(actions.parse(name), name)
    equal(actions.parse(" " .. name .. "\n"), name)
  end
  for _, bad in ipairs({ "", "regar", "Regar", "REGAR.", "REGAR ILUMINAR", "REGAR, ILUMINAR", "REGAR\nREGAR", "REGARR", "os.exit()",
    "AÇÃO", "\"REGAR\"", "REGAR\0", ("REGAR"):rep(40) }) do
    equal(actions.parse(bad), nil, bad)
  end
  equal(actions.parse(nil), nil)
end

tests["o manual tem as ações, a versão e o molde"] = function()
  local parsed = assert(manual.parse(assert(love.filesystem.read("manual.txt"))))
  assert(parsed.version and parsed.version >= 1, "sem versão")
  for _, name in ipairs(actions.names) do assert(parsed.system:find(name, 1, true), name) end
  assert(not parsed.system:find("#", 1, true) and not parsed.system:find("@pedido", 1, true))
  equal(manual.message({ template = 'P: "{pedido}"' }, "100% %1 {pedido}"), 'P: "100% %1 {pedido}"')
  equal(manual.parse("# só comentário\n"), nil)
  equal(manual.parse("texto sem molde\n"), nil)
end

tests["água e luz fazem a semente brotar; uma só não"] = function()
  local dry = Simulation.new()
  dry:shine()
  dry:shine()
  for _ = 1, 600 do dry:update(1 / 10) end
  equal(dry.growth, 0)
  local sim = Simulation.new()
  for i = 0, 1200 do
    if sim.moisture + sim.pending_water < 0.45 then sim:water() end
    if sim.light + sim.pending_light < 0.45 then sim:shine() end
    sim:update(1 / 10)
    if sim:sprouted() then return assert(i > 80, "brotou cedo demais") end
  end
  error("não brotou")
end

tests["quem demora a começar não perde o jogo"] = function()
  local game = ready_game()
  run(game, 120)
  game:choose("REGAR")
  run(game, 11)
  equal(game.sim:moisture_state(), "good")
end

tests["a simulação recusa excesso e o relatório segue o estado"] = function()
  local sim = Simulation.new()
  equal(sim:refusal("REGAR"), nil)
  assert(sim:report():find("água e de luz", 1, true))
  sim.moisture, sim.light = 0.75, 0.80
  assert(sim:refusal("REGAR") and sim:refusal("ILUMINAR"))
  assert(sim:report():find("Umidade em 75%", 1, true) and sim:report():find("crescendo", 1, true))
  sim.moisture = 0.95
  assert(sim:report():find("água demais", 1, true))
end

tests["edição de texto em UTF-8"] = function()
  local input = TextInput.new(8)
  assert(input:insert("ação"))
  input:backspace()
  input:backspace()
  equal(input.text, "aç")
  input:backspace()
  equal(input.text, "a")
  input:insert("é🌱b")
  input:left()
  input:backspace()
  equal(input.text, "aéb")
  input:home()
  input:right()
  input:delete()
  equal(input.text, "ab")
  input:home()
  input:backspace()
  input:finish()
  input:delete()
  equal(input.text, "ab")
  equal(input:insert("\xc3"), false, "UTF-8 quebrado")
  input:insert("ééééééééé")
  equal(input.text, "abéééééé", "limite em caracteres")
  input:clear()
  input:insert("a\n\tb\0c")
  equal(input.text, "a b c")
end

tests["uma sugestão só age depois do clique"] = function()
  local game, t = ready_game()
  assert(ask(game, "molhe a terra"))
  equal(game:submit(), false, "dois pedidos")
  equal(t.sent[1].text, "molhe a terra")
  t:reply("REGAR\n")
  local before = game.sim.moisture
  run(game, 3)
  equal(game.suggestion, "REGAR")
  assert(not game:busy() and game.sim.moisture <= before)
  assert(game:confirm())
  equal(game:confirm(), false, "clique duplo")
  run(game, 12)
  assert(not game:busy() and game.sim.moisture > before + 0.2)
  equal(game.robot.x, Game.HOME_X)
end

tests["recusar uma sugestão não muda nada"] = function()
  local game, t = ready_game()
  ask(game, "luz")
  t:reply("ILUMINAR")
  run(game, 0.1)
  game:cancel()
  equal(game.suggestion, nil)
  run(game, 3)
  assert(not game:busy() and game.lamp == 0)
end

tests["inspeção responde com a simulação, não com o modelo"] = function()
  local game, t = ready_game()
  ask(game, "como está?")
  t:reply("INSPECIONAR")
  game:update(0)
  equal(game.speech.text, game.sim:report())
end

tests["resposta fora das quatro palavras vira pergunta"] = function()
  local game, t = ready_game()
  for _, text in ipairs({ "REGAR, ILUMINAR", "rm -rf /", "", "regar" }) do
    ask(game, "algo")
    t:reply(text)
    run(game, 0.1)
    assert(game.speech.text:find("Não entendi", 1, true) and not game.suggestion and not game:busy(), text)
  end
  for _, status in ipairs({ "too_long", "cancelled" }) do
    ask(game, "algo")
    t:reply("REGAR", nil, status)
    run(game, 0.1)
    assert(not game.suggestion, status)
  end
end

tests["resposta atrasada não vale depois de ação, reinício ou cancelamento"] = function()
  for _, interrupt in ipairs({ function(g) g:choose("ILUMINAR") end, function(g) g:restart() end, function(g) g:cancel() end,
    function(g) g:choose("AJUDA") end }) do
    local game, t = ready_game()
    ask(game, "regue")
    local id = t.sent[1].id
    interrupt(game)
    equal(t.cancelled[1], id)
    t:reply("REGAR", id)
    run(game, 0.2)
    equal(game.suggestion, nil)
    assert(not game:busy() or game.act.name ~= "REGAR")
    -- And the next request is not confused with the old one.
    assert(ask(game, "como está?"))
    t:reply("REGAR", id)
    game:update(0)
    assert(game:thinking())
  end
end

tests["reinício no meio de uma ação volta ao começo"] = function()
  local game = ready_game()
  game:choose("REGAR")
  run(game, 2.2)
  game:restart()
  run(game, 3)
  assert(not game:busy() and game.sim.moisture < 0.17 and game.robot.x == Game.HOME_X)
end

tests["sem modelo os botões funcionam e o texto avisa"] = function()
  local t = fake()
  t.events[1] = { type = "unavailable", reason = "model" }
  local game = Game.new(Brain.new(t))
  game:update(0)
  equal(ask(game, "regue"), false)
  equal(game.input.text, "regue", "o texto fica")
  assert(game:choose("REGAR"))
  equal(game:choose("ILUMINAR"), false, "uma ação por vez")
  run(game, 12)
  assert(game.sim.moisture > 0.38)
end

tests["o modelo calado tem um limite de espera"] = function()
  local game, t = ready_game()
  ask(game, "oi")
  run(game, Brain.REPLY_SECONDS + 1)
  assert(not game:thinking() and #t.cancelled == 1 and game.speech.text:find("Demorei", 1, true))
end

tests["o modelo que cai no meio libera a conversa"] = function()
  local game, t = ready_game()
  ask(game, "oi")
  t.events[1] = { type = "unavailable", reason = "crash" }
  game:update(0)
  assert(not game:thinking() and game.brain.state == "unavailable")
end

-- The real library, without a model: it loads and refuses with a message.
tests["libpingo carrega e recusa um modelo que não existe"] = function()
  local path = os.getenv("PINGO_LIB")
  if not path then return "sem PINGO_LIB" end
  local ffi = require("ffi")
  local lib = assert(require("app.native").load(path))
  local err = ffi.new("char[?]", 512)
  assert(lib.pingo_open("nao-existe.smoe", "oi", 1, err, 512) == nil)
  assert(#ffi.string(err) > 0)
  assert(not require("app.native").load("nao-existe.dylib"))
end

return function()
  local names, failures = {}, 0
  for name in pairs(tests) do names[#names + 1] = name end
  table.sort(names)
  for _, name in ipairs(names) do
    local ok, result = pcall(tests[name])
    if not ok then failures = failures + 1 end
    local note = not ok and ": " .. tostring(result) or type(result) == "string" and " (pulado: " .. result .. ")" or ""
    print((ok and "ok     " or "FALHOU ") .. name .. note)
  end
  print(("%d testes, %d falha(s)"):format(#names, failures))
  return failures == 0 and 0 or 1
end
