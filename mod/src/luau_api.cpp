// luau_api.cpp - the Luau functions (table `roadplanner`) of the survey cart's script: it feeds heights on a game
// build whose ground the DLL cannot read, and it does the automatic earthwork.
#include "state.h"
#include "game_view.h"

static const MLLuau* lua = nullptr;

// roadplanner.requests(max) -> { id, x, z, id, x, z, ... }: the mini map's heights first, then the route's
static int L_requests(void* L) {
    int max = lua->checkinteger(L, 1);
    if (max < 1) max = 1;
    if (max > 2000) max = 2000;
    static std::vector<rp_request> buf;
    buf.resize((size_t)max);
    int n = 0;
    {
        std::unique_lock<std::mutex> lk(g_mx, std::try_to_lock);
        if (lk.owns_lock() && !ground::Ready()) {   // the DLL reads the ground itself when it can
            if (g_ov.active && g_ov.pending > 0) {
                const int NN = Overview::N * Overview::N;
                for (int scanned = 0; scanned < NN && n < max; scanned++) {
                    int k = g_ov.rr++ % NN;
                    if (g_ov.have[k]) continue;
                    double ox = g_ov.x_of(k % Overview::N), oz = g_ov.z_of(k / Overview::N);
                    auto hit = g_hcache.find(HKey(ox, oz));
                    if (hit != g_hcache.end()) {   // read before: fill it in, ask nothing
                        float hh = hit->second.h;
                        g_ov.h[k] = hh; g_ov.have[k] = 1; g_ov.pending--;
                        g_ov.lo = fminf(g_ov.lo, hh); g_ov.hi = fmaxf(g_ov.hi, hh);
                        continue;
                    }
                    buf[n].id = -(k + 1);
                    buf[n].x = g_ov.x_of(k % Overview::N);
                    buf[n].z = g_ov.z_of(k / Overview::N);
                    n++;
                }
            }
            if (g_rt && n < max) {
                int m = rp_route_requests(g_rt, buf.data() + n, max - n), kept = n;
                for (int i = n; i < n + m; i++) {
                    auto hit = g_hcache.find(HKey(buf[i].x, buf[i].z));
                    if (hit != g_hcache.end()) rp_route_supply(g_rt, buf[i].id, hit->second.h, hit->second.soil);
                    else buf[kept++] = buf[i];
                }
                n = kept;
                if (rp_route_status(g_rt) == RP_READY) g_cv.notify_all();
            }
        }
    }
    lua->createtable(L, n * 3, 0);
    for (int i = 0; i < n; i++) {
        lua->pushinteger(L, i * 3 + 1); lua->pushinteger(L, buf[i].id); lua->rawset(L, -3);
        lua->pushinteger(L, i * 3 + 2); lua->pushnumber(L, buf[i].x); lua->rawset(L, -3);
        lua->pushinteger(L, i * 3 + 3); lua->pushnumber(L, buf[i].z); lua->rawset(L, -3);
    }
    return 1;
}

// roadplanner.supply(id, height [, soil])
static int L_supply(void* L) {
    int id = lua->checkinteger(L, 1);
    double h = lua->checknumber(L, 2);
    double soil = lua->gettop(L) >= 3 && lua->type(L, 3) == 3 ? lua->checknumber(L, 3) : 1.0;
    // 4th argument: x, 5th: z, given only for a trusted reading (near the machine): those go in the cache
    bool cache = lua->gettop(L) >= 5 && lua->type(L, 4) == 3 && lua->type(L, 5) == 3;
    double cx = cache ? lua->checknumber(L, 4) : 0, cz = cache ? lua->checknumber(L, 5) : 0;
    // The worker holds the lock only while computing, when no route height is open: a height that
    // cannot be handed in now stays open and is asked again later.
    std::unique_lock<std::mutex> lk(g_mx, std::try_to_lock);
    if (!lk.owns_lock()) return 0;
    if (cache) g_hcache[HKey(cx, cz)] = HCell{ (float)h, (float)soil };
    if (id < 0) {
        int k = -id - 1;
        if (k < (int)g_ov.have.size() && !g_ov.have[k]) {
            g_ov.h[k] = (float)h; g_ov.have[k] = 1; g_ov.pending--;
            g_ov.lo = fminf(g_ov.lo, (float)h); g_ov.hi = fmaxf(g_ov.hi, (float)h);
        }
        return 0;
    }
    if (g_rt) {
        rp_route_supply(g_rt, id, h, soil);
        snprintf(g_status, sizeof g_status, "%s", rp_route_text(g_rt));
        g_progress = (float)rp_route_progress(g_rt);
        if (rp_route_status(g_rt) == RP_READY) g_cv.notify_all();
    }
    return 0;
}

// roadplanner.status() -> text, progress 0..1, done, seed
static int L_status(void* L) {
    std::unique_lock<std::mutex> lk(g_mx, std::try_to_lock);
    if (!lk.owns_lock()) { lua->pushstring(L, "calculando..."); lua->pushnumber(L, g_progress); lua->pushboolean(L, 0); lua->pushnumber(L, 0); return 4; }
    lua->pushstring(L, g_status);
    lua->pushnumber(L, g_progress);
    lua->pushboolean(L, g_snap.done);
    lua->pushnumber(L, (double)g_snap.seed);
    return 4;
}

// roadplanner.stake_count() -> n (0 until a plan is done)
static int L_stake_count(void* L) {
    std::unique_lock<std::mutex> lk(g_mx, std::try_to_lock);
    lua->pushinteger(L, lk.owns_lock() && g_snap.done ? (int)g_snap.stakes.size() : 0);
    return 1;
}

// roadplanner.stake(i) -> station, x, z, terrain, grade, delta   (i from 1; delta > 0 fill, < 0 cut)
static int L_stake(void* L) {
    int i = lua->checkinteger(L, 1) - 1;
    std::unique_lock<std::mutex> lk(g_mx, std::try_to_lock);
    if (!lk.owns_lock() || i < 0 || i >= (int)g_snap.stakes.size()) { lua->pushnil(L); return 1; }
    const rp_stake& s = g_snap.stakes[(size_t)i];
    lua->pushnumber(L, s.station); lua->pushnumber(L, s.x); lua->pushnumber(L, s.z);
    lua->pushnumber(L, s.terrain); lua->pushnumber(L, s.grade); lua->pushnumber(L, s.delta);
    return 6;
}

// roadplanner.points() -> { kind, x, z, radius, ... }  kind: "A", "B", "via", "prefer", "avoid"
static int L_points(void* L) {
    std::unique_lock<std::mutex> lk(g_mx, std::try_to_lock);
    struct P { const char* k; double x, z, r; };
    std::vector<P> ps;
    if (lk.owns_lock()) {
        if (g_marks.has_a) ps.push_back({ "A", g_marks.a.x, g_marks.a.z, 0 });
        if (g_marks.has_b) ps.push_back({ "B", g_marks.b.x, g_marks.b.z, 0 });
        static const char* names[3] = { "via", "prefer", "avoid" };
        for (const Guide& g : g_marks.guides) ps.push_back({ names[g.kind % 3], g.x, g.z, g.r });
    }
    lua->createtable(L, (int)ps.size() * 4, 0);
    int k = 1;
    for (const P& p : ps) {
        lua->pushinteger(L, k++); lua->pushstring(L, p.k); lua->rawset(L, -3);
        lua->pushinteger(L, k++); lua->pushnumber(L, p.x); lua->rawset(L, -3);
        lua->pushinteger(L, k++); lua->pushnumber(L, p.z); lua->rawset(L, -3);
        lua->pushinteger(L, k++); lua->pushnumber(L, p.r); lua->rawset(L, -3);
    }
    return 1;
}

// roadplanner.width() -> road width in metres
static int L_width(void* L) { lua->pushnumber(L, g_params.road_width); return 1; }

// roadplanner.native_view() -> true when the DLL draws the stakes itself (or the player hid them): no markers then
static int L_native_view(void* L) {
    lua->pushboolean(L, !g_show_world || GetTickCount64() - g_world_drawn < 1000);
    return 1;
}

void AddLuauFunctions() {
    if (ml->version >= 4 && ml->luau) {
        lua = ml->luau;
        ml->LuauFunction(MOD, "roadplanner", "requests", &L_requests);
        ml->LuauFunction(MOD, "roadplanner", "supply", &L_supply);
        ml->LuauFunction(MOD, "roadplanner", "status", &L_status);
        ml->LuauFunction(MOD, "roadplanner", "stake_count", &L_stake_count);
        ml->LuauFunction(MOD, "roadplanner", "stake", &L_stake);
        ml->LuauFunction(MOD, "roadplanner", "points", &L_points);
        ml->LuauFunction(MOD, "roadplanner", "width", &L_width);
        ml->LuauFunction(MOD, "roadplanner", "native_view", &L_native_view);
    } else {
        ml->Log(MOD, "loader sem API Luau (precisa da 2.3.0+): nada vai amostrar o terreno");
    }
}
