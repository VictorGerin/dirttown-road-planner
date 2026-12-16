-- road_planner.luau - the Luau half of the Road Planner mod.
--
-- Runs as a machine's script (format 2: [scripts] step / render). Needs the loader's extended
-- Luau (world, terrain, loader) and the road_planner.dll code mod (the `roadplanner` table).
--
--   step(dt)   : answers the planner's height requests with terrain.height / terrain.material
--                (a budget per tick), and, when switched on, flattens the road bed stake by stake.
--   render(dt) : shows the nearest stakes as markers, and a gauge with cut/fill at the nearest one.
--
-- Everything is guarded: without the loader or the DLL the machine still works, the script does nothing.

local MOD = "road_planner"
local BUDGET = 300            -- heights per tick (60 ticks/s): ~18 000 a second
local MARKERS = 20            -- stakes shown; the loader draws 32 markers at most
local POINT_MARKERS = 8       -- start, end and suggestions shown
local BUILD_PER_TICK = 1      -- flatten calls per tick when building (the game has an edit budget)

-- soil cost factor by material name; unknown names count as 1. Names other than "dirt" and "mud"
-- are guesses: read mods\modloader.log (luau: lines) to see which names your build reports.
local SOIL: { [string]: number } = {
	dirt = 1.0,
	gravel = 0.8,
	sand = 1.2,
	clay = 1.4,
	mud = 2.5,
	rock = 3.0,
	stone = 3.0,
}

local function ready(): boolean
	return roadplanner ~= nil and terrain ~= nil and loader ~= nil
end

local function soil_at(x: number, z: number, h: number): number
	local name = terrain.material(x, h - 0.2, z)
	if name == nil then return 1.0 end
	return SOIL[name] or 1.0
end

-- ------------------------------------------------------------------ sampling (step)
local function answer_requests()
	local req = roadplanner.requests(BUDGET)
	for i = 1, #req, 3 do
		local id, x, z = req[i], req[i + 1], req[i + 2]
		local h = terrain.height(x, z)
		if h ~= nil then
			roadplanner.supply(id, h, soil_at(x, z, h))
		end
	end
end

-- ------------------------------------------------------------------ building (step, host only)
local building = false
local next_stake = 1

local function build_tick()
	if not building then return end
	if not loader.is_host() then
		loader.toast("Road planner: so o host altera o terreno")
		building = false
		return
	end
	local n = roadplanner.stake_count()
	for _ = 1, BUILD_PER_TICK do
		if next_stake > n then
			building = false
			loader.toast("Road planner: leito terminado")
			return
		end
		local _, x, z, _, grade, _ = roadplanner.stake(next_stake)
		if x ~= nil then
			local r = math.min(12, roadplanner.width() * 0.5 + 1) -- terrain edits take 12 m at most
			terrain.flatten(x, z, r, grade)
		end
		next_stake += 1
	end
end

function step(dt: number)
	if not ready() then return end
	answer_requests()
	if loader.key_pressed(MOD, "build road") then
		building = not building
		if building then next_stake = 1 end
		loader.toast(building and "Road planner: terraplenando..." or "Road planner: terraplenagem parada")
	end
	build_tick()
end

-- ------------------------------------------------------------------ stakes on screen (render)
local function fmt_delta(d: number): string
	if d > 0.05 then return string.format("aterro %.2f m", d) end
	if d < -0.05 then return string.format("corte %.2f m", -d) end
	return "no greide"
end

local shown = 0
local shown_points = 0
local POINT_LABEL: { [string]: string } = {
	A = "INICIO", B = "FIM", via = "PASSAR AQUI", prefer = "PREFERIR (r %.0f m)", avoid = "EVITAR (r %.0f m)",
}

-- start, end and suggestions marked in the panel or on foot, nearest first
local function draw_points(me)
	local pts = roadplanner.points()
	local list: { { d: number, k: string, x: number, z: number, r: number } } = {}
	for i = 1, #pts, 4 do
		local k, x, z, r = pts[i], pts[i + 1], pts[i + 2], pts[i + 3]
		local dx, dz = x - me.x, z - me.z
		table.insert(list, { d = dx * dx + dz * dz, k = k, x = x, z = z, r = r })
	end
	table.sort(list, function(a, b) return a.d < b.d end)
	local count = math.min(POINT_MARKERS, #list)
	for i = 1, count do
		local p = list[i]
		local h = terrain.height(p.x, p.z) or me.y
		loader.marker("rp_point_" .. i, p.x, h + 3, p.z, string.format(POINT_LABEL[p.k] or p.k, p.r))
	end
	for i = count + 1, shown_points do loader.marker("rp_point_" .. i, nil) end
	shown_points = count
end

function render(dt: number)
	if not ready() then return end
	local me0 = loader.player_pos()
	if me0 ~= nil then draw_points(me0) end
	local text, progress, done, seed = roadplanner.status()
	if not done then
		if progress > 0 then loader.show("road_planner", "Estrada: " .. text) end
		return
	end
	local me = loader.player_pos()
	if me == nil then return end

	-- the MARKERS stakes nearest to the player
	local n = roadplanner.stake_count()
	local near: { { d: number, i: number } } = {}
	for i = 1, n do
		local _, x, z = roadplanner.stake(i)
		if x ~= nil then
			local dx, dz = x - me.x, z - me.z
			table.insert(near, { d = dx * dx + dz * dz, i = i })
		end
	end
	table.sort(near, function(a, b) return a.d < b.d end)

	local count = math.min(MARKERS, #near)
	for k = 1, count do
		local i = near[k].i
		local station, x, z, ground, grade, delta = roadplanner.stake(i)
		if station ~= nil then
			local label = string.format("E%d  +%.0f m\ngreide %.2f\n%s", i - 1, station, grade, fmt_delta(delta))
			loader.marker("rp_stake_" .. k, x, math.max(ground, grade) + 1.5, z, label)
			if k == 1 then loader.show("road_planner_seed", string.format("Estrada: semente %d", seed or 0)) end
		end
	end
	for k = count + 1, shown do loader.marker("rp_stake_" .. k, nil) end
	shown = count

	-- the nearest stake, live: how far the ground under you is from the grade there
	if count > 0 then
		local _, x, _, _, grade = roadplanner.stake(near[1].i)
		local here = terrain.height(me.x, me.z)
		if here ~= nil and x ~= nil then
			local diff = grade - here
			loader.gauge("rp_delta", "greide - chao (m)", diff, -3, 3)
			loader.show("road_planner", string.format("Estaca E%d: %s", near[1].i - 1, fmt_delta(diff)))
		end
	end
end
