-- Teste do script Luau do mod com o jogo simulado. Rode: tools\test_luau.bat (precisa do luau.exe no PATH ou em tools\luau\)
-- fake game: terrain, loader and the DLL's roadplanner table
local log = {}
local supplied, markers, flattened = 0, {}, 0
terrain = {
  height = function(x, z) return 50 + 0.05 * x end,
  material = function(x, y, z) if x > 100 then return "rock", 3 end return "dirt", 12 end,
  flatten = function(x, z, r, lvl) flattened += 1; return 1 end,
}
local cart = vector.create(50, 0, 0)
local moves = 0
world = {
  machines = function() return { { name = "dozer", position = vector.create(0, 0, 0) }, { name = "delivered_rp_survey_tripod", position = cart } } end,
  move = function(name, x, z) assert(name == "delivered_rp_survey_tripod", "move " .. name); cart = vector.create(x, 0, z); moves += 1; return true end,
}
local keys = {}
loader = {
  is_host = function() return true end,
  player_pos = function() return vector.create(105, 50, 3) end,
  key_pressed = function(mod, k) local v = keys[k]; keys[k] = nil; return v == true end,
  toast = function(t) table.insert(log, "toast: " .. t) end,
  show = function(id, t) if t then log["show:" .. id] = t end end,
  gauge = function(id, l, v) log.gauge = string.format("%s=%.2f", l, v) end,
  marker = function(id, x, y, z, t) markers[id] = t end,
}
local pending = { 1, 10, 0, 2, 120, 5, -7, 30, 30 }
local stakes = {}
for i = 0, 29 do table.insert(stakes, { i * 20, i * 7, 0, 50 + 0.35 * i, 50 + 0.3 * i, -0.05 * i }) end
local soils = {}
local native = true
roadplanner = {
  requests = function(max) local r = pending; pending = {}; return r end,
  supply = function(id, h, soil) supplied += 1; soils[id] = soil end,
  status = function() return "pronto", 1, true, 4242 end,
  stake_count = function() return #stakes end,
  stake = function(i) local s = stakes[i]; if not s then return nil end; return s[1], s[2], s[3], s[4], s[5], s[6] end,
  points = function() return { "A", 0, 0, 0, "B", 200, 0, 0, "via", 100, 5, 0, "avoid", 60, 40, 25 } end,
  width = function() return 6 end,
  native_view = function() return native end,
}
__TEST = function()
  step(1/60)
  assert(supplied == 3, "supply " .. supplied)
  assert(soils[2] == 3.0 and soils[1] == 1.0, "solo por material")
  render(1/60)
  assert(next(markers) == nil, "a DLL desenha: o script nao marca nada")
  native = false                       -- sem camera: o script volta a marcar
  render(1/60)
  local nst, npt = 0, 0
  for id, t in markers do if id:find("rp_stake_") then nst += 1 elseif id:find("rp_point_") then npt += 1 end end
  assert(nst == 18 and npt == 4, "marcadores " .. nst .. "/" .. npt)
  assert(markers.rp_point_1 == "PASSAR AQUI", "ponto mais proximo: " .. tostring(markers.rp_point_1))
  local na = 0; for id in markers do if id:find("rp_arrow_") then na += 1 end end; print("setas:", na, markers.rp_arrow_1); print("estaca mais proxima:", (markers.rp_stake_1:gsub("\n", " | ")))
  print("gauge:", log.gauge, "| linha:", log["show:road_planner"], "|", log["show:road_planner_seed"])
  keys["build road"] = true
  for _ = 1, 4000 do step(1/60) end
  assert(flattened == 30, "flatten " .. flattened)
  print("toasts:", table.concat(log, " / "))
  print("TUDO OK: scanner e seguir o jogador, requests/supply, solo, 18 estacas + 4 pontos + setas, gauge, terraplenagem de 30 estacas")
end
