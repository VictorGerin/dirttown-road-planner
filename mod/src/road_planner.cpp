// road_planner.cpp - the Road Planner code mod for the Dirt Town Mod Loader (4.x).
//
// What this DLL does
//   * owns the planner route (core/rp.c) and runs its heavy steps (A*, grade DP) on a worker thread;
//   * reads a coarse overview of the site for the mini map (heights asked through the same Luau queue);
//   * adds Luau functions (table `roadplanner`) so a machine script feeds it terrain heights
//     (terrain.height is only reachable from Luau) and reads stakes and points back for markers;
//   * draws a panel with the game's Dear ImGui: mini map where the player clicks the start, the end
//     and suggestions (must pass / prefer / avoid), the preview coloured by cut and fill, the profile,
//     weight sliders, the seed, and save / load of a project;
//   * keys: the same marks on foot, at the player's position;
//   * reads the ground itself on the game build it knows (game_view.cpp), so no machine is needed to plan;
//   * draws the stakes, the road line and an arrow to the nearest stake over the game's picture.
//
// The Luau side is mod/road_planner/scripts/road_planner.luau. See docs/arquitetura.md and docs/interface.md.
#include "paper.h"   // modloader.h + Dear ImGui (the game's 1.92.9 docking build)
#include "game_view.h"

extern "C" {
#include "rp.h"
}

#include <algorithm>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

static const char* const MOD = "road_planner";
static const MLApi* ml = nullptr;
static HMODULE g_self = nullptr;

// ------------------------------------------------------------------ state (all under g_mx)
struct Guide { int kind; double x, z, r, s; };   // rp_guide kinds: 0 via, 1 prefer, 2 avoid

struct Snapshot {                       // the last result, for the panel and Luau
    std::vector<rp_vec2> path;
    std::vector<rp_stake> stakes;
    std::vector<float> samples;         // x, z, level (thinned)
    double length = 0, cut = 0, fill = 0, max_grade = 0;
    int total_samples = 0, reexpansions = 0;
    uint64_t seed = 0;
    bool done = false;
};

struct Overview {                       // coarse height grid for the mini map
    static const int N = 256;
    double cx = 0, cz = 0, size = 1024;  // centre and side, metres
    std::vector<float> h;               // N*N
    std::vector<unsigned char> have;
    int pending = 0, rr = 0;
    bool active = false;
    float lo = 0, hi = 1;
    double cell() const { return size / N; }
    double x_of(int i) const { return cx - size * 0.5 + (i + 0.5) * cell(); }
    double z_of(int j) const { return cz - size * 0.5 + (j + 0.5) * cell(); }
};

static std::mutex g_mx;
static std::condition_variable g_cv;
static rp_route* g_rt = nullptr;
static rp_params g_params;
static float g_balance = 0.5f;
static rp_vec2 g_a{}, g_b{};
static bool g_has_a = false, g_has_b = false;
static std::vector<Guide> g_guides;
static uint64_t g_seed = 1;
static bool g_seed_random = false;
static Snapshot g_snap;
static Overview g_ov;
// heights already read this session (0.5 m grid): a new map or route takes them from here, not from the game
struct HCell { float h, soil; };
static std::unordered_map<uint64_t, HCell> g_hcache;
static uint64_t HKey(double x, double z) {
    return ((uint64_t)(uint32_t)(int32_t)floor(x * 2.0) << 32) | (uint32_t)(int32_t)floor(z * 2.0);
}
static char g_status[200] = "marque o inicio e o fim (no mini mapa ou a pe)";
static float g_progress = 0;
static std::atomic<bool> g_quit{false};
static bool g_open = false;
static std::atomic<uintptr_t> g_site{0};
static char g_project[48] = "projeto";
static int g_io = 0;                    // 1 save, 2 load: done by the worker

// what is drawn over the world: built by the tick, read by the frame, so drawing never waits for the planner
struct WorldPlan {
    struct Post { double x, z, ground, grade, nx, nz; };     // nx, nz: across the road, unit
    struct Flag { int kind; double x, z, ground, r; };       // -2 start, -1 end, else the guide's kind
    std::vector<Post> posts;
    std::vector<Flag> flags;
    double half = 3;                    // half the road's width
};
static std::mutex g_world_mx;
static std::shared_ptr<const WorldPlan> g_world;
static std::atomic<bool> g_show_world{true};
static std::atomic<ULONGLONG> g_world_drawn{0};   // when the camera was last found

// ------------------------------------------------------------------ planning
static void TakeSnapshot() {
    const rp_result* r = rp_route_result(g_rt);
    g_snap.path.assign(r->path, r->path + (r->path ? r->path_count : 0));
    g_snap.stakes.assign(r->stakes, r->stakes + (r->stakes ? r->stake_count : 0));
    g_snap.samples.clear();
    for (int sg = 0; sg < rp_route_segments(g_rt); sg++) {
        const double* s;
        int n = rp_samples(rp_route_segment(g_rt, sg), &s);
        int stride = n > 4000 ? n / 4000 : 1;
        for (int i = 0; i < n; i += stride) {
            g_snap.samples.push_back((float)s[i * 4]);
            g_snap.samples.push_back((float)s[i * 4 + 1]);
            g_snap.samples.push_back((float)s[i * 4 + 3]);
        }
    }
    g_snap.length = r->length; g_snap.cut = r->cut; g_snap.fill = r->fill; g_snap.max_grade = r->max_grade;
    g_snap.total_samples = r->samples; g_snap.reexpansions = r->reexpansions;
    g_snap.done = rp_route_status(g_rt) == RP_DONE;
}

static void StartPlan() {
    if (!g_has_a || !g_has_b) { snprintf(g_status, sizeof g_status, "marque o inicio e o fim primeiro"); return; }
    if (g_seed_random) g_seed = (GetTickCount64() * 2654435761ull) % 1000000ull + 1;
    if (g_rt) rp_route_destroy(g_rt);
    rp_params p = g_params;
    rp_params_balance(&p, g_balance);
    p.seed = g_seed;
    std::vector<rp_guide> gs;
    for (const Guide& g : g_guides) gs.push_back(rp_guide{ g.kind, g.x, g.z, g.r, g.s });
    g_rt = rp_route_create(&p, g_a, g_b, gs.data(), (int)gs.size());
    g_snap = Snapshot{};
    g_snap.seed = g_seed;
    snprintf(g_status, sizeof g_status, "%s", g_rt ? rp_route_text(g_rt) : "sem memoria");
    g_cv.notify_all();
}

static void StartOverview(double cx, double cz, double size) {
    g_ov.cx = cx; g_ov.cz = cz; g_ov.size = size;
    g_ov.h.assign(Overview::N * Overview::N, 0.0f);
    g_ov.have.assign(Overview::N * Overview::N, 0);
    g_ov.pending = Overview::N * Overview::N;
    g_ov.rr = 0;
    g_ov.active = true;
    g_ov.lo = 1e9f; g_ov.hi = -1e9f;
}

// ------------------------------------------------------------------ projects (text files next to the DLL)
static std::string ProjectPath() {
    char dll[MAX_PATH];
    DWORD n = GetModuleFileNameA(g_self, dll, MAX_PATH);
    std::string dir(dll, n);
    dir = dir.substr(0, dir.find_last_of("\\/") + 1) + "projects\\";
    CreateDirectoryA(dir.c_str(), nullptr);
    std::string name;
    for (const char* c = g_project; *c; c++)
        if (isalnum((unsigned char)*c) || *c == '_' || *c == '-') name += *c;
    if (name.empty()) name = "projeto";
    return dir + name + ".txt";
}

static void SaveProject() {
    std::string path = ProjectPath();
    FILE* f = fopen(path.c_str(), "w");
    if (!f) { snprintf(g_status, sizeof g_status, "nao consegui gravar %s", path.c_str()); return; }
    const rp_params& p = g_params;
    fprintf(f, "version=1\nseed=%llu\nbalance=%.6f\n", (unsigned long long)g_seed, g_balance);
    fprintf(f, "grade_ideal=%.6f\ngrade_max=%.6f\nw_grade=%.6f\nw_curve=%.6f\nw_soil=%.6f\n", p.grade_ideal, p.grade_max, p.w_grade, p.w_curve, p.w_soil);
    fprintf(f, "road_width=%.6f\ncell_coarse=%.6f\ncell_fine=%.6f\nstation_spacing=%.6f\njitter=%.6f\n", p.road_width, p.cell_coarse, p.cell_fine, p.station_spacing, p.jitter);
    if (g_has_a) fprintf(f, "a=%.4f,%.4f\n", g_a.x, g_a.z);
    if (g_has_b) fprintf(f, "b=%.4f,%.4f\n", g_b.x, g_b.z);
    for (const Guide& g : g_guides) fprintf(f, "guide=%d,%.4f,%.4f,%.4f,%.4f\n", g.kind, g.x, g.z, g.r, g.s);
    fclose(f);
    snprintf(g_status, sizeof g_status, "projeto salvo: %s", path.c_str());
}

static void LoadProject() {
    std::string path = ProjectPath();
    FILE* f = fopen(path.c_str(), "r");
    if (!f) { snprintf(g_status, sizeof g_status, "nao encontrei %s", path.c_str()); return; }
    rp_params p; rp_params_default(&p);
    std::vector<Guide> gs;
    bool ha = false, hb = false; rp_vec2 a{}, b{};
    unsigned long long seed = g_seed; float bal = g_balance;
    char line[256];
    while (fgets(line, sizeof line, f)) {
        char key[32]; char val[200];
        if (sscanf(line, "%31[^=]=%199[^\n]", key, val) != 2) continue;
        double v = atof(val);
        if (!strcmp(key, "seed")) seed = strtoull(val, nullptr, 10);
        else if (!strcmp(key, "balance")) bal = (float)v;
        else if (!strcmp(key, "grade_ideal")) p.grade_ideal = v;
        else if (!strcmp(key, "grade_max")) p.grade_max = v;
        else if (!strcmp(key, "w_grade")) p.w_grade = v;
        else if (!strcmp(key, "w_curve")) p.w_curve = v;
        else if (!strcmp(key, "w_soil")) p.w_soil = v;
        else if (!strcmp(key, "road_width")) p.road_width = v;
        else if (!strcmp(key, "cell_coarse")) p.cell_coarse = v;
        else if (!strcmp(key, "cell_fine")) p.cell_fine = v;
        else if (!strcmp(key, "station_spacing")) p.station_spacing = v;
        else if (!strcmp(key, "jitter")) p.jitter = v;
        else if (!strcmp(key, "a")) ha = sscanf(val, "%lf,%lf", &a.x, &a.z) == 2;
        else if (!strcmp(key, "b")) hb = sscanf(val, "%lf,%lf", &b.x, &b.z) == 2;
        else if (!strcmp(key, "guide")) {
            Guide g{};
            if (sscanf(val, "%d,%lf,%lf,%lf,%lf", &g.kind, &g.x, &g.z, &g.r, &g.s) == 5) gs.push_back(g);
        }
    }
    fclose(f);
    g_params = p; g_seed = seed; g_balance = bal; g_seed_random = false;
    g_has_a = ha; g_a = a; g_has_b = hb; g_b = b; g_guides = gs;
    snprintf(g_status, sizeof g_status, "projeto carregado (semente %llu): clique Planejar para repetir", seed);
}

// worker: runs rp_route_step (A*, grade) and file work off the game's threads
static void Worker() {
    std::unique_lock<std::mutex> lk(g_mx);
    while (!g_quit) {
        g_cv.wait_for(lk, std::chrono::milliseconds(50));
        if (g_io == 1) { SaveProject(); g_io = 0; }
        if (g_io == 2) { LoadProject(); g_io = 0; }
        if (!g_rt || rp_route_status(g_rt) != RP_READY) continue;
        rp_route_step(g_rt);             // holds the lock: Luau calls use try_lock and skip a tick
        TakeSnapshot();
        snprintf(g_status, sizeof g_status, "%s", rp_route_text(g_rt));
        g_progress = (float)rp_route_progress(g_rt);
        if (rp_route_status(g_rt) == RP_DONE) ml->Toast("Road planner: tracado pronto");
        if (rp_route_status(g_rt) == RP_FAILED) ml->Toast("Road planner: falhou (veja o painel)");
    }
}

// ------------------------------------------------------------------ Luau functions (table roadplanner)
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
        if (g_has_a) ps.push_back({ "A", g_a.x, g_a.z, 0 });
        if (g_has_b) ps.push_back({ "B", g_b.x, g_b.z, 0 });
        static const char* names[3] = { "via", "prefer", "avoid" };
        for (const Guide& g : g_guides) ps.push_back({ names[g.kind % 3], g.x, g.z, g.r });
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

// ------------------------------------------------------------------ panel helpers
enum Tool { T_START, T_END, T_VIA, T_PREFER, T_AVOID, T_ERASE };
static int g_tool = T_START;
static float g_new_r = 40, g_new_s = 0.6f;
static bool g_new_forbid = true;
static float g_zoom = 1, g_panx = 0, g_panz = 0;   // view of the mini map
static bool g_show_samples = false;

static ImU32 DeltaColour(double d) {        // red cut, blue fill, green on grade
    double a = fmin(fabs(d) / 2.0, 1.0);
    if (fabs(d) < 0.1) return IM_COL32(40, 150, 40, 255);
    if (d < 0) return IM_COL32(150 + (int)(100 * a), 60 - (int)(40 * a), 40, 255);
    return IM_COL32(40, 90 - (int)(40 * a), 150 + (int)(100 * a), 255);
}

static void AddGuide(int kind, double x, double z) {
    Guide g{ kind, x, z, kind == 0 ? 0.0 : (double)g_new_r, 0.0 };
    if (kind == RP_GUIDE_PREFER) g.s = g_new_s;
    if (kind == RP_GUIDE_AVOID) g.s = g_new_forbid ? 0.0 : g_new_s * 5.0;
    g_guides.push_back(g);
}

static void EraseNearest(double x, double z, double maxd) {
    int best = -1; double bd = maxd;
    for (size_t i = 0; i < g_guides.size(); i++) {
        double d = hypot(g_guides[i].x - x, g_guides[i].z - z);
        if (d < bd) { bd = d; best = (int)i; }
    }
    if (best >= 0) g_guides.erase(g_guides.begin() + best);
}

// the mini map: overview hillshade, samples, preview coloured by cut / fill, points; click to mark
static void DrawMiniMap(float side) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 o = ImGui::GetCursorScreenPos();
    ImVec2 sz(side, side);
    ImGui::InvisibleButton("##minimap", sz, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
    bool hovered = ImGui::IsItemHovered();
    dl->AddRectFilled(o, ImVec2(o.x + side, o.y + side), IM_COL32(205, 195, 150, 255));
    dl->PushClipRect(o, ImVec2(o.x + side, o.y + side), true);

    // world <-> screen: the overview square fills the map at zoom 1; north (+z) up
    double view = g_ov.size / g_zoom;
    double vcx = g_ov.cx + g_panx, vcz = g_ov.cz + g_panz;
    float k = (float)(side / view);
    auto P = [&](double x, double z) { return ImVec2(o.x + side * 0.5f + (float)(x - vcx) * k, o.y + side * 0.5f - (float)(z - vcz) * k); };
    auto W = [&](ImVec2 s, double* x, double* z) { *x = vcx + (s.x - o.x - side * 0.5f) / k; *z = vcz - (s.y - o.y - side * 0.5f) / k; };

    // hillshade of the overview
    if (!g_ov.h.empty()) {
        const int N = Overview::N;
        float span = g_ov.hi > g_ov.lo ? g_ov.hi - g_ov.lo : 1;
        double c = g_ov.cell();
        for (int j = 0; j < N; j++)
            for (int i = 0; i < N; i++) {
                int q = j * N + i;
                if (g_ov.have[q] != 1) continue;                  // 2: off the map
                float h = g_ov.h[q];
                float hx = (i + 1 < N && g_ov.have[q + 1] == 1) ? g_ov.h[q + 1] - h : 0;
                float hz = (j + 1 < N && g_ov.have[q + N] == 1) ? g_ov.h[q + N] - h : 0;
                float shade = 0.75f + 0.25f * (-hx + hz) / (float)c * 4.0f;
                shade = fminf(fmaxf(shade, 0.35f), 1.15f);
                float e = (h - g_ov.lo) / span;
                int r = (int)fminf(255, (95 + 120 * e) * shade), g = (int)fminf(255, (125 + 75 * e) * shade), b = (int)fminf(255, (75 + 45 * e) * shade);
                double x = g_ov.x_of(i), z = g_ov.z_of(j);
                ImVec2 a = P(x - c * 0.5, z + c * 0.5), bq = P(x + c * 0.5, z - c * 0.5);
                dl->AddRectFilled(a, ImVec2(bq.x + 1, bq.y + 1), IM_COL32(r, g, b, 255));
            }
    }
    if (g_show_samples)
        for (size_t i = 0; i + 2 < g_snap.samples.size(); i += 3) {
            ImVec2 s = P(g_snap.samples[i], g_snap.samples[i + 1]);
            dl->AddRectFilled(s, ImVec2(s.x + 1.5f, s.y + 1.5f), IM_COL32(60, 60, 160, 110));
        }

    // preview: path, coloured stake to stake by cut / fill
    const auto& st = g_snap.stakes;
    if (st.size() >= 2) {
        for (size_t i = 0; i + 1 < st.size(); i++)
            dl->AddLine(P(st[i].x, st[i].z), P(st[i + 1].x, st[i + 1].z), DeltaColour(0.5 * (st[i].delta + st[i + 1].delta)), 3.5f * paper::S());
        for (const rp_stake& s : st) dl->AddCircleFilled(P(s.x, s.z), 1.8f * paper::S(), paper::kInk);
    } else {
        for (size_t i = 0; i + 1 < g_snap.path.size(); i++)
            dl->AddLine(P(g_snap.path[i].x, g_snap.path[i].z), P(g_snap.path[i + 1].x, g_snap.path[i + 1].z), IM_COL32(120, 120, 120, 200), 2.0f);
    }

    // suggestions
    int vi = 0;
    for (const Guide& g : g_guides) {
        ImVec2 c = P(g.x, g.z);
        char t[16];
        if (g.kind == RP_GUIDE_VIA) {
            dl->AddCircle(c, 6 * paper::S(), paper::kInk, 0, 2.5f);
            snprintf(t, sizeof t, "P%d", ++vi);
            dl->AddText(ImVec2(c.x + 7, c.y - 7), paper::kInk, t);
        } else {
            ImU32 col = g.kind == RP_GUIDE_PREFER ? IM_COL32(30, 140, 30, 255) : IM_COL32(190, 30, 30, 255);
            dl->AddCircle(c, (float)g.r * k, col, 0, 2.0f);
            if (g.kind == RP_GUIDE_AVOID && g.s <= 0) dl->AddCircleFilled(c, (float)g.r * k, IM_COL32(190, 30, 30, 50));
            dl->AddText(ImVec2(c.x - 4, c.y - 7), col, g.kind == RP_GUIDE_PREFER ? "+" : "x");
        }
    }
    if (g_has_a) { ImVec2 c = P(g_a.x, g_a.z); dl->AddCircleFilled(c, 6 * paper::S(), IM_COL32(30, 120, 30, 255)); dl->AddText(ImVec2(c.x + 7, c.y - 7), paper::kInk, "A"); }
    if (g_has_b) { ImVec2 c = P(g_b.x, g_b.z); dl->AddCircleFilled(c, 6 * paper::S(), IM_COL32(170, 30, 30, 255)); dl->AddText(ImVec2(c.x + 7, c.y - 7), paper::kInk, "B"); }
    double me[3];
    uintptr_t site = g_site.load();
    if (site && ml->PlayerPos(site, me)) {
        ImVec2 c = P(me[0], me[2]);
        dl->AddCircle(c, 5 * paper::S(), IM_COL32(255, 255, 255, 255), 0, 2.0f);
        dl->AddCircleFilled(c, 2.5f * paper::S(), IM_COL32(0, 0, 0, 255));
        // arrow to the nearest stake
        int best = -1; double bd = 1e18;
        for (size_t i = 0; i < st.size(); i++) {
            double dx = st[i].x - me[0], dz = st[i].z - me[2], d = dx * dx + dz * dz;
            if (d < bd) { bd = d; best = (int)i; }
        }
        if (best >= 0 && bd > 4.0) {
            ImVec2 t = P(st[best].x, st[best].z);
            float vx = t.x - c.x, vy = t.y - c.y, len = sqrtf(vx * vx + vy * vy);
            if (len > 1) {
                vx /= len; vy /= len;
                ImU32 col = IM_COL32(255, 200, 0, 255);
                dl->AddLine(c, t, col, 3.0f * paper::S());
                float a = 9 * paper::S();
                dl->AddTriangleFilled(t, ImVec2(t.x - vx * a - vy * a * 0.6f, t.y - vy * a + vx * a * 0.6f),
                                      ImVec2(t.x - vx * a + vy * a * 0.6f, t.y - vy * a - vx * a * 0.6f), col);
                char d[32]; snprintf(d, sizeof d, "E%d  %.0f m", best, sqrt(bd));
                dl->AddText(ImVec2(t.x + 8, t.y + 4), paper::kInk, d);
            }
        }
    }

    // the cursor: coordinates and the tool's preview circle
    if (hovered) {
        ImVec2 m = ImGui::GetIO().MousePos;
        double x, z;
        W(m, &x, &z);
        if (g_tool == T_PREFER || g_tool == T_AVOID)
            dl->AddCircle(m, g_new_r * k, IM_COL32(0, 0, 0, 120), 0, 1.0f);
        char t[48];
        snprintf(t, sizeof t, "%.0f, %.0f", x, z);
        dl->AddText(ImVec2(o.x + 6, o.y + side - 20 * paper::S()), paper::kInk, t);

        if (ImGui::IsItemClicked(ImGuiMouseButton_Left)) {
            switch (g_tool) {
                case T_START: g_a = { x, z }; g_has_a = true; break;
                case T_END: g_b = { x, z }; g_has_b = true; break;
                case T_VIA: AddGuide(RP_GUIDE_VIA, x, z); break;
                case T_PREFER: AddGuide(RP_GUIDE_PREFER, x, z); break;
                case T_AVOID: AddGuide(RP_GUIDE_AVOID, x, z); break;
                case T_ERASE: EraseNearest(x, z, 20.0 / k + 40); break;
            }
        }
        if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) EraseNearest(x, z, 20.0 / k + 40);
        float wheel = ImGui::GetIO().MouseWheel;
        if (wheel != 0) {                   // zoom around the cursor
            float nz = fminf(fmaxf(g_zoom * (wheel > 0 ? 1.25f : 0.8f), 1.0f), 16.0f);
            double nview = g_ov.size / nz;
            g_panx = (float)(x - (m.x - o.x - side * 0.5f) * nview / side - g_ov.cx);
            g_panz = (float)(z + (m.y - o.y - side * 0.5f) * nview / side - g_ov.cz);
            g_zoom = nz;
        }
        if (ImGui::IsMouseDragging(ImGuiMouseButton_Middle)) {
            ImVec2 d = ImGui::GetIO().MouseDelta;
            g_panx -= d.x / k; g_panz += d.y / k;
        }
    }
    dl->PopClipRect();
    dl->AddRect(o, ImVec2(o.x + side, o.y + side), paper::kRule);
}

static void DrawProfile(ImVec2 size) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 o = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("##profile", size);
    dl->AddRect(o, ImVec2(o.x + size.x, o.y + size.y), paper::kRule);
    const auto& st = g_snap.stakes;
    if (st.size() < 2) return;
    double lo = 1e9, hi = -1e9;
    for (const rp_stake& s : st) { lo = fmin(lo, fmin(s.terrain, s.grade)); hi = fmax(hi, fmax(s.terrain, s.grade)); }
    double span = fmax(hi - lo, 1.0), L = st.back().station > 0 ? st.back().station : 1;
    auto P = [&](double ch, double h) {
        return ImVec2(o.x + 6 + (float)(ch / L) * (size.x - 12), o.y + size.y - 6 - (float)((h - lo) / span) * (size.y - 12));
    };
    for (size_t i = 0; i + 1 < st.size(); i++) {   // cut / fill filled between the lines
        ImVec2 t0 = P(st[i].station, st[i].terrain), t1 = P(st[i + 1].station, st[i + 1].terrain);
        ImVec2 g0 = P(st[i].station, st[i].grade), g1 = P(st[i + 1].station, st[i + 1].grade);
        ImU32 c = DeltaColour(0.5 * (st[i].delta + st[i + 1].delta));
        ImVec4 v = ImGui::ColorConvertU32ToFloat4(c); v.w = 0.35f;
        dl->AddQuadFilled(t0, t1, g1, g0, ImGui::ColorConvertFloat4ToU32(v));
    }
    for (size_t i = 0; i + 1 < st.size(); i++) {
        dl->AddLine(P(st[i].station, st[i].terrain), P(st[i + 1].station, st[i + 1].terrain), IM_COL32(120, 85, 40, 255), 1.5f);
        dl->AddLine(P(st[i].station, st[i].grade), P(st[i + 1].station, st[i + 1].grade), paper::kRed, 2.0f);
    }
    ImVec2 m = ImGui::GetIO().MousePos;
    if (ImGui::IsItemHovered() && m.x > o.x + 6) {   // the stake under the cursor
        double ch = (m.x - o.x - 6) / (size.x - 12) * L;
        size_t best = 0;
        for (size_t i = 1; i < st.size(); i++) if (fabs(st[i].station - ch) < fabs(st[best].station - ch)) best = i;
        ImVec2 a = P(st[best].station, lo), b = P(st[best].station, hi);
        dl->AddLine(ImVec2(a.x, o.y + 2), ImVec2(b.x, o.y + size.y - 2), IM_COL32(0, 0, 0, 120));
        ImGui::SetTooltip("E%zu  +%.0f m\nterreno %.2f  greide %.2f\n%s %.2f m", best, st[best].station, st[best].terrain,
                          st[best].grade, st[best].delta < 0 ? "corte" : "aterro", fabs(st[best].delta));
    }
}

static bool ToolButton(const char* label, int tool, float w) {
    bool r = paper::Button(label, ImVec2(w, 0), g_tool == tool);
    if (r) g_tool = tool;
    return r;
}

// ------------------------------------------------------------------ the stakes over the game's picture
// Drawn on top of the picture: a post behind a hill shows through it.
static const double SEE = 250, LABELS = 60, ON_STAKE = 1.5;   // metres

static ImU32 Fade(ImU32 c, double dist) {
    double a = dist < SEE * 0.6 ? 1.0 : fmax(0.0, (SEE - dist) / (SEE * 0.4));
    return (c & ~IM_COL32_A_MASK) | ((ImU32)((c >> IM_COL32_A_SHIFT) * a) << IM_COL32_A_SHIFT);
}
static void Line3(ImDrawList* dl, const View& v, double ax, double ay, double az, double bx, double by, double bz, ImU32 col, float px) {
    double a[3] = { ax, ay, az }, b[3] = { bx, by, bz };
    float l[4];
    if (v.Line(a, b, l)) dl->AddLine(ImVec2(l[0], l[1]), ImVec2(l[2], l[3]), col, px);
}
static void Tag(ImDrawList* dl, ImVec2 foot, const char* text, ImU32 edge, float size) {   // a paper tag, its bottom at foot
    paper::Font f(paper::fBold, size);
    ImVec2 sz = ImGui::CalcTextSize(text);
    float pad = paper::Px(5);
    ImVec2 a(foot.x - sz.x * 0.5f - pad, foot.y - sz.y - pad * 2), b(foot.x + sz.x * 0.5f + pad, foot.y);
    dl->AddRectFilled(a, b, IM_COL32(240, 224, 166, 235), 3 * paper::S());
    dl->AddRect(a, b, edge, 3 * paper::S(), 0, paper::Px(2));
    dl->AddText(ImVec2(a.x + pad, a.y + pad), paper::kInk, text);
}
static void DeltaText(double d, char* t, size_t n) {
    if (d > 0.05) snprintf(t, n, "aterro %.2f m", d);
    else if (d < -0.05) snprintf(t, n, "corte %.2f m", -d);
    else snprintf(t, n, "no greide");
}

static void DrawWorld(uintptr_t site) {
    std::shared_ptr<const WorldPlan> w;
    { std::lock_guard<std::mutex> lk(g_world_mx); w = g_world; }
    double me[3];
    if (!w || (w->posts.empty() && w->flags.empty()) || !ml->PlayerPos(site, me)) return;
    ViewCam cam; View v;
    ImVec2 scr = ImGui::GetIO().DisplaySize;
    if (!camera::Get(site, &cam) || !v.Set(cam, scr.x, scr.y)) return;
    g_world_drawn = GetTickCount64();
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    const float S = paper::S();
    const auto& ps = w->posts;
    auto dist = [&](double x, double z) { return hypot(x - me[0], z - me[2]); };

    // the finished road: its centre line (colour: cut / fill) and its two edges, at the grade's height
    int best = -1; double bd = 1e18;
    for (size_t i = 0; i < ps.size(); i++) {
        double d = dist(ps[i].x, ps[i].z);
        if (d < bd) { bd = d; best = (int)i; }
        if (i + 1 >= ps.size() || d > SEE) continue;
        const WorldPlan::Post &a = ps[i], &b = ps[i + 1];
        Line3(dl, v, a.x, a.grade, a.z, b.x, b.grade, b.z, Fade(DeltaColour(0.5 * (a.grade - a.ground + b.grade - b.ground)), d), 3 * S);
        for (int side = -1; side <= 1; side += 2) {
            double h = side * w->half;
            Line3(dl, v, a.x + a.nx * h, a.grade, a.z + a.nz * h, b.x + b.nx * h, b.grade, b.z + b.nz * h, Fade(IM_COL32(255, 255, 255, 150), d), 1.5f * S);
        }
    }
    // the stakes: a wooden post with a coloured top, a cross bar at the grade's height, far ones first
    static std::vector<std::pair<double, int>> order;
    order.clear();
    for (size_t i = 0; i < ps.size(); i++) { double d = dist(ps[i].x, ps[i].z); if (d < SEE) order.push_back({ -d, (int)i }); }
    std::sort(order.begin(), order.end());
    for (auto& o : order) {
        const WorldPlan::Post& p = ps[(size_t)o.second];
        double d = -o.first, delta = p.grade - p.ground, top = fmax(p.ground, p.grade) + 1.2;
        ImU32 col = Fade(DeltaColour(delta), d);
        float th = (float)fmin(fmax(70.0 / fmax(d, 1.0), 2.0), 7.0) * S;
        Line3(dl, v, p.x, p.ground, p.z, p.x, top, p.z, Fade(IM_COL32(20, 15, 8, 200), d), th + 2 * S);
        Line3(dl, v, p.x, p.ground, p.z, p.x, top, p.z, Fade(IM_COL32(222, 184, 120, 255), d), th);
        Line3(dl, v, p.x, top - 0.3, p.z, p.x, top, p.z, col, th + 1 * S);
        Line3(dl, v, p.x - p.nx * 0.4, p.grade, p.z - p.nz * 0.4, p.x + p.nx * 0.4, p.grade, p.z + p.nz * 0.4, col, th);
        float sx, sy;
        if (d < LABELS && v.Point(p.x, top, p.z, &sx, &sy)) {
            char t[64], dt[32];
            DeltaText(delta, dt, sizeof dt);
            snprintf(t, sizeof t, d < 25 || o.second == best ? "E%d  %s" : "E%d", o.second, dt);
            Tag(dl, ImVec2(sx, sy - 4 * S), t, DeltaColour(delta), o.second == best ? 17.0f : 13.0f);
        }
    }
    // start, end and suggestions
    static const char* const names[5] = { "INICIO", "FIM", "PASSAR AQUI", "PREFERIR", "EVITAR" };
    static const ImU32 cols[5] = { IM_COL32(30, 140, 30, 255), IM_COL32(190, 40, 30, 255), IM_COL32(60, 60, 60, 255), IM_COL32(30, 140, 30, 255), IM_COL32(190, 30, 30, 255) };
    for (const auto& f : w->flags) {
        int k = (f.kind + 2) % 5;
        double d = dist(f.x, f.z);
        Line3(dl, v, f.x, f.ground, f.z, f.x, f.ground + 4, f.z, cols[k], 3 * S);
        float sx, sy;
        if (!v.Point(f.x, f.ground + 4, f.z, &sx, &sy)) continue;
        char t[64]; snprintf(t, sizeof t, "%s  %.0f m", names[k], d);
        Tag(dl, ImVec2(sx, sy), t, cols[k], 14);
    }
    // the arrow: turns with the view, points to the nearest stake
    if (best < 0) return;
    const WorldPlan::Post& n = ps[(size_t)best];
    char dt[32], t[96];
    DeltaText(n.grade - n.ground, dt, sizeof dt);
    ImVec2 c(scr.x * 0.5f, fmaxf(ml->NoticeBottom(), 0.0f) + 70 * S);
    if (bd <= ON_STAKE) {
        snprintf(t, sizeof t, "VOCE ESTA NA ESTACA E%d   %s", best, dt);
        Tag(dl, ImVec2(c.x, c.y + 14 * S), t, IM_COL32(40, 150, 40, 255), 20);
        return;
    }
    float ang = (float)v.Turn(n.x, n.z, me[0], me[2]), sa = sinf(ang), ca = cosf(ang), r = 26 * S;
    auto At = [&](float right, float ahead) { return ImVec2(c.x + (right * ca + ahead * sa) * r, c.y + (right * sa - ahead * ca) * r); };
    ImVec2 tip = At(0, 1), l = At(-0.7f, -0.8f), m = At(0, -0.4f), q = At(0.7f, -0.8f);
    dl->AddTriangleFilled(tip, l, m, IM_COL32(255, 200, 0, 255));
    dl->AddTriangleFilled(tip, m, q, IM_COL32(235, 165, 0, 255));
    ImVec2 rim[4] = { tip, q, m, l };
    dl->AddPolyline(rim, 4, IM_COL32(20, 15, 8, 255), ImDrawFlags_Closed, 2 * S);
    snprintf(t, sizeof t, "E%d   %.0f m   %s", best, bd, dt);
    Tag(dl, ImVec2(c.x, c.y + 62 * S), t, IM_COL32(200, 150, 0, 255), 16);
}

static void OnFrame(uintptr_t site) {
    if (!g_open && !g_show_world) return;
    MLImGui g;
    if (!ml->ImGui(&g)) return;
    paper::Begin(g);
    if (g_show_world) DrawWorld(site);
    if (!g_open) return;
    const float S = paper::S();
    ImGui::SetNextWindowSize(ImVec2(560 * S, 1000 * S), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowPos(ImVec2(40 * S, 40 * S), ImGuiCond_FirstUseEver);
    if (ImGui::Begin("##road_planner", nullptr, ImGuiWindowFlags_NoTitleBar)) {
        paper::Sheet();
        if (paper::Title("PLANEJADOR DE ESTRADAS", "Fechar")) { g_open = false; ml->FreeMouse(MOD, 0); }
        std::lock_guard<std::mutex> lk(g_mx);
        double me[3];
        uintptr_t st = g_site.load();
        bool here = st && ml->PlayerPos(st, me) != 0;

        // --- map
        paper::Sub("Mini mapa");
        static float area = 1024;
        paper::Slider("##area", "Area do mapa (m)", &area, 256, 2048, "%.0f");
        if (!g_ov.active && here) StartOverview(me[0], me[2], area);   // first time: read around the player
        if (paper::Button("Ler mapa em volta de mim", ImVec2(260 * S, 0), false) && here) {
            StartOverview(me[0], me[2], area); g_zoom = 1; g_panx = g_panz = 0;
        }
        ImGui::SameLine();
        if (paper::Button("Recentrar", ImVec2(130 * S, 0), false)) { g_zoom = 1; g_panx = g_panz = 0; }
        if (g_ov.active && g_ov.pending > 0)
            ImGui::Text("lendo o relevo: %d de %d pontos", Overview::N * Overview::N - g_ov.pending, Overview::N * Overview::N);

        const float tw = 84 * S;
        ToolButton("Inicio", T_START, tw); ImGui::SameLine();
        ToolButton("Fim", T_END, tw); ImGui::SameLine();
        ToolButton("Passar", T_VIA, tw); ImGui::SameLine();
        ToolButton("Preferir", T_PREFER, tw); ImGui::SameLine();
        ToolButton("Evitar", T_AVOID, tw); ImGui::SameLine();
        ToolButton("Apagar", T_ERASE, tw);
        if (g_tool == T_PREFER || g_tool == T_AVOID) {
            paper::Slider("##nr", "Raio (m)", &g_new_r, 10, 300, "%.0f");
            if (g_tool == T_PREFER) paper::Slider("##ns", "Forca da preferencia", &g_new_s, 0.1f, 0.9f, "%.2f");
            else {
                ImGui::Checkbox("Proibido (senao so caro)", &g_new_forbid);
                if (!g_new_forbid) paper::Slider("##ns", "Custo extra", &g_new_s, 0.1f, 0.9f, "%.2f");
            }
        }
        DrawMiniMap(520 * S);
        ImGui::TextDisabled("clique: marca  |  direito: apaga  |  roda: zoom  |  botao do meio: arrasta");
        bool show = g_show_world;
        if (ImGui::Checkbox("Estacas no mundo", &show)) g_show_world = show;
        ImGui::SameLine();
        ImGui::Checkbox("Mostrar amostras", &g_show_samples);
        ImGui::SameLine();
        if (paper::Button("Limpar sugestoes", ImVec2(200 * S, 0), false)) g_guides.clear();

        // --- weights
        paper::Sub("Pesos");
        paper::Slider("##bal", "Curta  <->  Menos terra", &g_balance, 0, 1, "%.2f");
        float gi = (float)(g_params.grade_ideal * 100), gm = (float)(g_params.grade_max * 100);
        float cu = (float)g_params.w_curve, so = (float)g_params.w_soil, wd = (float)g_params.road_width;
        float gr = (float)g_params.w_grade, cf = (float)g_params.cell_fine, sp = (float)g_params.station_spacing;
        if (paper::Slider("##gi", "Rampa ideal %", &gi, 1, 20, "%.1f")) g_params.grade_ideal = gi / 100.0;
        if (paper::Slider("##gm", "Rampa maxima %", &gm, 2, 30, "%.1f")) g_params.grade_max = fmax(gm, gi + 0.5f) / 100.0;
        if (paper::Slider("##gr", "Peso da rampa", &gr, 0, 20, "%.1f")) g_params.w_grade = gr;
        if (paper::Slider("##cu", "Suavidade das curvas", &cu, 0, 10, "%.1f")) g_params.w_curve = cu;
        if (paper::Slider("##so", "Evitar rocha / lama", &so, 0, 5, "%.1f")) g_params.w_soil = so;
        if (paper::Slider("##wd", "Largura da estrada (m)", &wd, 3, 20, "%.1f")) g_params.road_width = wd;
        if (paper::Slider("##cf", "Resolucao final (m)", &cf, 1, 16, "%.0f")) g_params.cell_fine = cf;
        if (paper::Slider("##sp", "Distancia entre estacas (m)", &sp, 5, 50, "%.0f")) g_params.station_spacing = sp;

        // --- seed and run
        paper::Sub("Semente e calculo");
        ImGui::SetNextItemWidth(180 * S);
        ImGui::InputScalar("Semente", ImGuiDataType_U64, &g_seed);
        ImGui::SameLine();
        ImGui::Checkbox("Nova a cada calculo", &g_seed_random);
        if (paper::Button("Planejar", ImVec2(150 * S, 0), false)) StartPlan();
        ImGui::SameLine();
        if (paper::Button("Outra alternativa", ImVec2(200 * S, 0), false)) { g_seed++; g_seed_random = false; StartPlan(); }
        char val[32];
        snprintf(val, sizeof val, "%.0f %%", g_progress * 100);
        paper::Gauge("Progresso", g_progress, val, paper::kInk);
        ImGui::TextWrapped("%s", g_status);
        ImGui::TextDisabled("mesma semente + mesmos pontos e pesos + mesmo terreno = mesmo resultado");

        // --- result
        paper::Sub("Perfil (terreno marrom, greide vermelho)");
        DrawProfile(ImVec2(520 * S, 130 * S));
        if (g_snap.done)
            ImGui::Text("semente %llu: %.0f m | corte %.0f m3 | aterro %.0f m3 | rampa max %.1f %% | %zu estacas",
                        (unsigned long long)g_snap.seed, g_snap.length, g_snap.cut, g_snap.fill, g_snap.max_grade * 100, g_snap.stakes.size());

        // --- project
        paper::Sub("Projeto");
        ImGui::SetNextItemWidth(200 * S);
        ImGui::InputText("##proj", g_project, sizeof g_project);
        ImGui::SameLine();
        if (paper::Button("Salvar", ImVec2(110 * S, 0), false)) { g_io = 1; g_cv.notify_all(); }
        ImGui::SameLine();
        if (paper::Button("Carregar", ImVec2(110 * S, 0), false)) { g_io = 2; g_cv.notify_all(); }
    }
    ImGui::End();
}

// ------------------------------------------------------------------ the ground, read by the DLL (main thread)
// Answers the open heights of the mini map and the route, about 2 ms of work a tick.
static void ReadGround(uintptr_t site) {
    if (!ground::Ready()) return;
    std::unique_lock<std::mutex> lk(g_mx, std::try_to_lock);
    if (!lk.owns_lock()) return;                // the planner is computing: nothing is open then
    static LARGE_INTEGER freq{};
    if (!freq.QuadPart) QueryPerformanceFrequency(&freq);
    LARGE_INTEGER t0, t1;
    QueryPerformanceCounter(&t0);
    auto spent = [&] { QueryPerformanceCounter(&t1); return (t1.QuadPart - t0.QuadPart) * 1000.0 / freq.QuadPart > 2.0; };
    // a page of ground that is still on its way comes a few ticks after it was asked for; after 3 s take what there is
    static ULONGLONG waiting = 0;
    ULONGLONG now = GetTickCount64();
    bool take_stale = waiting && now - waiting > 3000, left = false, got = false;

    if (g_ov.active && g_ov.pending > 0) {
        const int N = Overview::N, NN = N * N;
        for (int k = 0; k < NN; k++) {
            if ((k & 255) == 0 && spent()) break;
            int q = g_ov.rr++ % NN;
            if (g_ov.have[q]) continue;
            double h;
            ground::Read r = ground::Height(site, g_ov.x_of(q % N), g_ov.z_of(q / N), &h);
            if (r == ground::FAIL) return;
            if (r == ground::STALE && !take_stale) { left = true; continue; }
            got = true;
            g_ov.pending--;
            if (r == ground::OUTSIDE) { g_ov.have[q] = 2; continue; }
            g_ov.h[q] = (float)h; g_ov.have[q] = 1;
            g_ov.lo = fminf(g_ov.lo, (float)h); g_ov.hi = fmaxf(g_ov.hi, (float)h);
        }
    }
    if (g_rt && rp_route_status(g_rt) != RP_READY && rp_route_status(g_rt) != RP_DONE && rp_route_status(g_rt) != RP_FAILED) {
        static rp_request buf[256];
        bool any = false;
        while (!spent()) {
            int m = rp_route_requests(g_rt, buf, 256), done = 0;
            for (int i = 0; i < m; i++) {
                double h;
                ground::Read r = ground::Height(site, buf[i].x, buf[i].z, &h);
                if (r == ground::FAIL) return;
                if (r == ground::STALE && !take_stale) { left = true; continue; }
                // off the map there is no ground: so dear that a road goes there only when a mark is there
                rp_route_supply(g_rt, buf[i].id, h, r == ground::OUTSIDE ? 50.0 : ground::Soil(site, buf[i].x, h, buf[i].z));
                done++;
            }
            if (done) any = got = true;
            if (!done) break;
        }
        if (any) {
            snprintf(g_status, sizeof g_status, "%s", rp_route_text(g_rt));
            g_progress = (float)rp_route_progress(g_rt);
            if (rp_route_status(g_rt) == RP_READY) g_cv.notify_all();
        }
    }
    if (!left || got) waiting = 0;
    else if (!waiting) waiting = now;
}

// 10 times a second: the stakes and flags to draw, with the ground as it is now (it changes while you dig)
static void BuildWorld(uintptr_t site) {
    static ULONGLONG last = 0;
    ULONGLONG now = GetTickCount64();
    double me[3];
    if (now - last < 100 || !ml->PlayerPos(site, me)) return;
    std::unique_lock<std::mutex> lk(g_mx, std::try_to_lock);
    if (!lk.owns_lock()) return;
    last = now;
    auto w = std::make_shared<WorldPlan>();
    auto here = [&](double x, double z, double fallback) {
        double h;
        ground::Read r = ground::Height(site, x, z, &h);
        return r == ground::FAIL || r == ground::OUTSIDE ? fallback : h;
    };
    w->half = g_params.road_width * 0.5;
    if (g_snap.done) {
        const auto& st = g_snap.stakes;
        w->posts.reserve(st.size());
        for (size_t i = 0; i < st.size(); i++) {
            const rp_stake &a = st[i ? i - 1 : 0], &b = st[i + 1 < st.size() ? i + 1 : i];
            double dx = b.x - a.x, dz = b.z - a.z, l = hypot(dx, dz);
            if (l < 1e-6) { dx = 1; dz = 0; l = 1; }
            w->posts.push_back({ st[i].x, st[i].z, here(st[i].x, st[i].z, st[i].terrain), st[i].grade, -dz / l, dx / l });
        }
    }
    if (g_has_a) w->flags.push_back({ -2, g_a.x, g_a.z, here(g_a.x, g_a.z, me[1]), 0 });
    if (g_has_b) w->flags.push_back({ -1, g_b.x, g_b.z, here(g_b.x, g_b.z, me[1]), 0 });
    for (const Guide& q : g_guides) w->flags.push_back({ q.kind % 3, q.x, q.z, here(q.x, q.z, me[1]), q.r });
    lk.unlock();
    std::lock_guard<std::mutex> lw(g_world_mx);
    g_world = w;
}

// ------------------------------------------------------------------ keys (on foot / in a machine)
static void OnTick(uintptr_t site) {
    g_site = site;
    ReadGround(site);
    BuildWorld(site);
    if (ml->KeyPressed(MOD, "show stakes")) {
        g_show_world = !g_show_world;
        ml->Toast(g_show_world ? "Road planner: estacas visiveis" : "Road planner: estacas escondidas");
    }
    if (ml->KeyPressed(MOD, "panel")) { g_open = !g_open; ml->FreeMouse(MOD, g_open ? 1 : 0); }
    double p[3];
    struct { const char* key; int what; const char* note; } keys[] = {
        { "set start", 0, "inicio marcado" }, { "set end", 1, "fim marcado" },
        { "add via", 2, "ponto obrigatorio adicionado" }, { "add prefer", 3, "ponto de preferencia adicionado" },
        { "add avoid", 4, "area a evitar adicionada" }, { "remove guide", 5, "sugestao mais proxima removida" },
    };
    for (auto& k : keys) {
        if (!ml->KeyPressed(MOD, k.key) || !ml->PlayerPos(site, p)) continue;
        std::lock_guard<std::mutex> lk(g_mx);
        switch (k.what) {
            case 0: g_a = { p[0], p[2] }; g_has_a = true; break;
            case 1: g_b = { p[0], p[2] }; g_has_b = true; break;
            case 2: AddGuide(RP_GUIDE_VIA, p[0], p[2]); break;
            case 3: AddGuide(RP_GUIDE_PREFER, p[0], p[2]); break;
            case 4: AddGuide(RP_GUIDE_AVOID, p[0], p[2]); break;
            case 5: EraseNearest(p[0], p[2], 1e9); break;
        }
        char t[96];
        snprintf(t, sizeof t, "Road planner: %s", k.note);
        ml->Toast(t);
    }
    if (ml->KeyPressed(MOD, "plan")) { std::lock_guard<std::mutex> lk(g_mx); StartPlan(); }
}

BOOL WINAPI DllMain(HINSTANCE h, DWORD why, LPVOID) {
    if (why == DLL_PROCESS_DETACH) { g_quit = true; return TRUE; }
    if (why != DLL_PROCESS_ATTACH) return TRUE;
    g_self = h;
    DisableThreadLibraryCalls(h);
    if (!(ml = MLBind())) return TRUE;
    rp_params_default(&g_params);
    ml->Log(MOD, ground::Init(ml) ? "terreno: lido direto do jogo, sem carrinho"
                                  : "terreno: versao do jogo desconhecida, precisa do carrinho de topografia");
    ml->Log(MOD, camera::Init(ml) ? "estacas: desenhadas na tela, pela camera do jogo"
                                  : "estacas: versao do jogo desconhecida, ficam so as marcas do script");
    if (!ml->Subscribe(MOD, ML_TICK, (void*)&OnTick)) ml->Log(MOD, "sem o evento tick: teclas desligadas");
    if (!ml->Subscribe(MOD, ML_FRAME, (void*)&OnFrame)) ml->Log(MOD, "sem o evento frame: painel desligado");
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
    std::thread(Worker).detach();
    ml->Log(MOD, "pronto");
    return TRUE;
}
