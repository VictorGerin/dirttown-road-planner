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
local MARKERS = 18            -- stakes shown; the loader draws 32 markers at most (18 + 8 points + 4 arrows)
local ARROWS = 4              -- arrows on the ground towards the nearest stake
local ARROW_STEP = 4          -- metres between arrows
local ON_STAKE = 1.5          -- closer than this: "you are on the stake"
local shown_arrows = 0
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
	return roadplanner ~= nil and terrain ~= nil and loader ~= nil and world ~= nil
end

local function soil_at(x: number, z: number, h: number): number
	local name = terrain.material(x, h - 0.2, z)
	if name == nil then return 1.0 end
	return SOIL[name] or 1.0
end

-- ------------------------------------------------------------------ the cart as a scanner (step)
-- The game only reads the ground correctly near this machine. So heights are answered only within
-- READ_RADIUS of the cart (the others stay open: the DLL asks again), and the cart is put down
-- (world.move) where the open points are, or next to the player when nothing is open.
local READ_RADIUS = 150       -- metres around the cart where terrain.height is trusted
local FOLLOW_DIST = 180       -- idle: the cart comes to the player when farther than this
local SCANNER = false        -- scanner/follow: off (user preferred the map before)
local SETTLE_TICKS = 45       -- after a move: wait for the ground there to load
local MY_ITEM = "rp_survey_tripod"

local building = false
local my_name: string? = nil
local settle = 0

local function my_pos(): vector?
	for _, m in world.machines() do
		if my_name == nil and string.find(m.name, MY_ITEM, 1, true) then my_name = m.name end
		if m.name == my_name then return m.position end
	end
	return nil
end

local function move_to(x: number, z: number)
	if not SCANNER then return end
	if my_name ~= nil and world.move(my_name, x, z) then settle = SETTLE_TICKS end
end

local function near(p: vector, x: number, z: number, r: number): boolean
	local dx, dz = p.x - x, p.z - z
	return dx * dx + dz * dz <= r * r
end

-- ------------------------------------------------------------------ sampling (step)
local function answer_requests()
	if settle > 0 then settle -= 1; return end
	local me = my_pos()
	if me == nil then return end
	local req = roadplanner.requests(BUDGET)
	local answered, fx, fz = 0, nil, nil
	for i = 1, #req, 3 do
		local id, x, z = req[i], req[i + 1], req[i + 2]
		local trusted = near(me, x, z, READ_RADIUS)
		if not SCANNER or trusted then
			local h = terrain.height(x, z)
			if h ~= nil then
				if trusted then
					roadplanner.supply(id, h, soil_at(x, z, h), x, z) -- x, z: the DLL keeps it in its cache
				else
					roadplanner.supply(id, h, soil_at(x, z, h))
				end
				answered += 1
			end
		elseif fx == nil then
			fx, fz = x, z
		end
	end
	if answered == 0 and fx ~= nil then
		move_to(fx, fz)                                   -- scanner: go where the open points are
	elseif #req == 0 and not building then
		local p = loader.player_pos()
		if p ~= nil and not near(me, p.x, p.z, FOLLOW_DIST) then
			move_to(p.x + 8, p.z + 8)                     -- idle: keep up with the player
		end
	end
end

-- ------------------------------------------------------------------ building (step, host only)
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
			if settle > 0 then return end
			local me = my_pos()
			if SCANNER and me ~= nil and not near(me, x, z, READ_RADIUS * 0.5) then
				move_to(x + 6, z + 6)                     -- the ground is edited near the cart only
				return
			end
			local r = math.min(12, roadplanner.width() * 0.5 + 1) -- terrain edits take 12 m at most
			terrain.flatten(x, z, r, grade)
		end
		next_stake += 1
	end
end

local function _step_unused(dt: number)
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
	-- the DLL draws the stakes, the road line and the arrow itself when it finds the game's camera
	if roadplanner.native_view and roadplanner.native_view() then return end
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

	-- the nearest stake, live: arrows on the ground towards it, and what to do once there
	local arrows = 0
	if count > 0 then
		local _, x, z, _, grade = roadplanner.stake(near[1].i)
		local here = terrain.height(me.x, me.z)
		if x ~= nil then
			local dx, dz = x - me.x, z - me.z
			local dist = math.sqrt(dx * dx + dz * dz)
			local name = string.format("E%d", near[1].i - 1)
			if dist <= ON_STAKE then
				local what = here ~= nil and fmt_delta(grade - here) or ""
				loader.show("road_planner", string.format("VOCE ESTA NA ESTACA %s  (%s)", name, what))
			else
				-- a trail of arrows from you to the stake, ARROW_STEP apart
				local ux, uz = dx / dist, dz / dist
				for a = 1, ARROWS do
					local s = a * ARROW_STEP
					if s >= dist then break end
					local ax, az = me.x + ux * s, me.z + uz * s
					local ah = terrain.height(ax, az) or me.y
					loader.marker("rp_arrow_" .. a, ax, ah + 0.8, az, a == ARROWS and string.format(">> %s", name) or ">>")
					arrows = a
				end
				loader.show("road_planner", string.format("Siga as setas >> ate a estaca %s: %.0f m", name, dist))
			end
			if here ~= nil then loader.gauge("rp_delta", "greide - chao (m)", grade - here, -3, 3) end
		end
	end
	for a = arrows + 1, shown_arrows do loader.marker("rp_arrow_" .. a, nil) end
	shown_arrows = arrows
end
