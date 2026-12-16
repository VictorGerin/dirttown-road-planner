// road_planner.cpp - the Road Planner code mod for the Dirt Town Mod Loader (4.x).
//
// What this DLL does
//   * owns the planner (core/rp.c) and runs its heavy steps (A*, grade DP) on a worker thread;
//   * adds Luau functions (table `roadplanner`) so a machine script can feed it terrain heights
//     (terrain.height is only reachable from Luau) and read the stakes back to draw markers;
//   * draws a panel with the game's Dear ImGui: weight sliders, plan view, profile, totals;
//   * keys: set start / set end at the player's position, open the panel, plan.
//
// The Luau side is mod/road_planner/scripts/road_planner.luau. See docs/arquitetura.md.
#include "paper.h"   // modloader.h + Dear ImGui (the game's 1.92.9 docking build)

extern "C" {
#include "rp.h"
}

#include <atomic>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <mutex>
#include <thread>
#include <vector>

static const char* const MOD = "road_planner";
static const MLApi* ml = nullptr;

// ------------------------------------------------------------------ state
struct Snapshot {                       // what the panel and Luau read; copied under g_mx
    std::vector<rp_vec2> path;
    std::vector<rp_stake> stakes;
    std::vector<float> samples;         // x, z, level (a thinned copy for the plan view)
    double length = 0, cut = 0, fill = 0, max_grade = 0;
    int total_samples = 0, reexpansions = 0;
    bool done = false;
};

static std::mutex g_mx;                 // guards everything below
static std::condition_variable g_cv;
static rp_planner* g_pl = nullptr;
static rp_params g_params;
static float g_balance = 0.5f;
static rp_vec2 g_a{}, g_b{};
static bool g_has_a = false, g_has_b = false;
static uint64_t g_seed = 1;
static Snapshot g_snap;
static char g_status[160] = "marque o inicio e o fim";
static float g_progress = 0;
static std::atomic<bool> g_quit{false};
static bool g_open = false;
static std::atomic<uintptr_t> g_site{0};   // the session object from the last tick, for PlayerPos in the panel

static void TakeSnapshot() {            // g_mx held
    const rp_result* r = rp_get_result(g_pl);
    g_snap.path.assign(r->path, r->path + r->path_count);
    g_snap.stakes.assign(r->stakes, r->stakes + (r->stakes ? r->stake_count : 0));
    const double* s; int n = rp_samples(g_pl, &s);
    g_snap.samples.clear();
    int stride = n > 6000 ? n / 6000 : 1;
    for (int i = 0; i < n; i += stride) {
        g_snap.samples.push_back((float)s[i * 4]);
        g_snap.samples.push_back((float)s[i * 4 + 1]);
        g_snap.samples.push_back((float)s[i * 4 + 3]);
    }
    g_snap.length = r->length; g_snap.cut = r->cut; g_snap.fill = r->fill; g_snap.max_grade = r->max_grade;
    g_snap.total_samples = n; g_snap.reexpansions = r->reexpansions;
    g_snap.done = rp_status_of(g_pl) == RP_DONE;
}

static void StartPlan() {               // g_mx held
    if (!g_has_a || !g_has_b) { snprintf(g_status, sizeof g_status, "marque o inicio e o fim primeiro"); return; }
    if (g_pl) rp_destroy(g_pl);
    rp_params p = g_params;
    rp_params_balance(&p, g_balance);
    p.seed = g_seed;
    g_pl = rp_create(&p, g_a, g_b);
    g_snap = Snapshot{};
    snprintf(g_status, sizeof g_status, "%s", g_pl ? rp_status_text(g_pl) : "sem memoria");
    g_cv.notify_all();
}

// worker: runs rp_step (A*, grade) off the game's threads
static void Worker() {
    std::unique_lock<std::mutex> lk(g_mx);
    while (!g_quit) {
        g_cv.wait_for(lk, std::chrono::milliseconds(50));
        if (!g_pl || rp_status_of(g_pl) != RP_READY) continue;
        rp_step(g_pl);                   // holds the lock: Luau calls use try_lock and skip a tick
        TakeSnapshot();
        snprintf(g_status, sizeof g_status, "%s", rp_status_text(g_pl));
        g_progress = (float)rp_progress(g_pl);
        if (rp_status_of(g_pl) == RP_DONE) ml->Toast("Road planner: tracado pronto");
        if (rp_status_of(g_pl) == RP_FAILED) ml->Toast("Road planner: falhou (veja o painel)");
    }
}

// ------------------------------------------------------------------ Luau functions (table roadplanner)
static const MLLuau* lua = nullptr;

// roadplanner.requests(max) -> { id, x, z, id, x, z, ... } (empty while nothing is needed)
static int L_requests(void* L) {
    int max = lua->checkinteger(L, 1);
    if (max < 1) max = 1;
    if (max > 2000) max = 2000;
    static std::vector<rp_request> buf;
    int n = 0;
    {
        std::unique_lock<std::mutex> lk(g_mx, std::try_to_lock);
        if (lk.owns_lock() && g_pl) {
            buf.resize((size_t)max);
            n = rp_requests(g_pl, buf.data(), max);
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
    // The worker holds the lock only while computing, and then every height is already in: a
    // height that cannot be handed in now stays open and is asked again later.
    std::unique_lock<std::mutex> lk(g_mx, std::try_to_lock);
    if (lk.owns_lock() && g_pl) {
        rp_supply(g_pl, id, h, soil);
        snprintf(g_status, sizeof g_status, "%s", rp_status_text(g_pl));
        g_progress = (float)rp_progress(g_pl);
        if (rp_status_of(g_pl) == RP_READY) g_cv.notify_all();
    }
    return 0;
}

// roadplanner.status() -> text, progress 0..1, done
static int L_status(void* L) {
    std::unique_lock<std::mutex> lk(g_mx, std::try_to_lock);
    if (!lk.owns_lock()) { lua->pushstring(L, "calculando..."); lua->pushnumber(L, g_progress); lua->pushboolean(L, 0); return 3; }
    lua->pushstring(L, g_status);
    lua->pushnumber(L, g_progress);
    lua->pushboolean(L, g_snap.done);
    return 3;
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

// roadplanner.width() -> road width in metres
static int L_width(void* L) { lua->pushnumber(L, g_params.road_width); return 1; }

// ------------------------------------------------------------------ panel
static void DrawPlan(ImVec2 size) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 o = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("##plan", size);
    dl->AddRect(o, ImVec2(o.x + size.x, o.y + size.y), paper::kRule);
    if (!g_has_a && !g_has_b) return;
    double x0 = fmin(g_a.x, g_b.x), x1 = fmax(g_a.x, g_b.x), z0 = fmin(g_a.z, g_b.z), z1 = fmax(g_a.z, g_b.z);
    for (size_t i = 0; i + 2 < g_snap.samples.size(); i += 3) {
        x0 = fmin(x0, g_snap.samples[i]); x1 = fmax(x1, g_snap.samples[i]);
        z0 = fmin(z0, g_snap.samples[i + 1]); z1 = fmax(z1, g_snap.samples[i + 1]);
    }
    double span = fmax(fmax(x1 - x0, z1 - z0), 10.0) * 1.05;
    double cx = 0.5 * (x0 + x1), cz = 0.5 * (z0 + z1);
    float k = (float)(fmin(size.x, size.y) / span);
    auto P = [&](double x, double z) {   // north (+z) up
        return ImVec2(o.x + size.x * 0.5f + (float)(x - cx) * k, o.y + size.y * 0.5f - (float)(z - cz) * k);
    };
    static const ImU32 lc[4] = { IM_COL32(150, 130, 60, 120), IM_COL32(60, 120, 160, 120), IM_COL32(150, 60, 150, 120), IM_COL32(60, 140, 60, 120) };
    for (size_t i = 0; i + 2 < g_snap.samples.size(); i += 3) {
        int lv = (int)g_snap.samples[i + 2];
        if (lv < 0) continue;
        dl->AddRectFilled(P(g_snap.samples[i], g_snap.samples[i + 1]), ImVec2(P(g_snap.samples[i], g_snap.samples[i + 1]).x + 1.5f, P(g_snap.samples[i], g_snap.samples[i + 1]).y + 1.5f), lc[lv & 3]);
    }
    for (size_t i = 0; i + 1 < g_snap.path.size(); i++)
        dl->AddLine(P(g_snap.path[i].x, g_snap.path[i].z), P(g_snap.path[i + 1].x, g_snap.path[i + 1].z), paper::kRed, 2.0f * paper::S());
    for (const rp_stake& s : g_snap.stakes) dl->AddCircleFilled(P(s.x, s.z), 2.0f * paper::S(), paper::kInk);
    if (g_has_a) dl->AddCircleFilled(P(g_a.x, g_a.z), 5 * paper::S(), IM_COL32(40, 120, 40, 255));
    if (g_has_b) dl->AddCircleFilled(P(g_b.x, g_b.z), 5 * paper::S(), IM_COL32(160, 40, 40, 255));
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
    for (size_t i = 0; i + 1 < st.size(); i++) {
        dl->AddLine(P(st[i].station, st[i].terrain), P(st[i + 1].station, st[i + 1].terrain), IM_COL32(120, 85, 40, 255), 1.5f);
        dl->AddLine(P(st[i].station, st[i].grade), P(st[i + 1].station, st[i + 1].grade), paper::kRed, 2.0f);
    }
}

static void OnFrame(uintptr_t site) {
    (void)site;
    if (!g_open) return;
    MLImGui g;
    if (!ml->ImGui(&g)) return;
    paper::Begin(g);
    const float S = paper::S();
    ImGui::SetNextWindowSize(ImVec2(520 * S, 860 * S), ImGuiCond_Always);
    ImGui::SetNextWindowPos(ImVec2(40 * S, 80 * S), ImGuiCond_FirstUseEver);
    if (ImGui::Begin("##road_planner", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize)) {
        paper::Sheet();
        if (paper::Title("PLANEJADOR DE ESTRADAS", "Fechar")) { g_open = false; ml->FreeMouse(MOD, 0); }
        std::lock_guard<std::mutex> lk(g_mx);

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

        paper::Sub("Pontos");
        double p[3];
        uintptr_t site_now = g_site.load();
        bool here = site_now && ml->PlayerPos(site_now, p) != 0;
        if (paper::Button("Inicio aqui", ImVec2(150 * S, 0), g_has_a) && here) { g_a = { p[0], p[2] }; g_has_a = true; }
        ImGui::SameLine();
        if (paper::Button("Fim aqui", ImVec2(150 * S, 0), g_has_b) && here) { g_b = { p[0], p[2] }; g_has_b = true; }
        ImGui::Text("A %s  (%.0f, %.0f)    B %s  (%.0f, %.0f)", g_has_a ? "ok" : "--", g_a.x, g_a.z, g_has_b ? "ok" : "--", g_b.x, g_b.z);

        paper::Sub("Calcular");
        if (paper::Button("Planejar", ImVec2(150 * S, 0), false)) StartPlan();
        ImGui::SameLine();
        if (paper::Button("Outra alternativa", ImVec2(200 * S, 0), false)) { g_seed++; StartPlan(); }
        char val[32];
        snprintf(val, sizeof val, "%.0f %%", g_progress * 100);
        paper::Gauge("Progresso", g_progress, val, paper::kInk);
        ImGui::TextWrapped("%s  (semente %llu)", g_status, (unsigned long long)g_seed);

        paper::Sub("Planta");
        DrawPlan(ImVec2(480 * S, 260 * S));
        paper::Sub("Perfil (terreno marrom, greide vermelho)");
        DrawProfile(ImVec2(480 * S, 120 * S));
        if (g_snap.done)
            ImGui::Text("%.0f m   corte %.0f m3   aterro %.0f m3   rampa max %.1f %%   %zu estacas",
                        g_snap.length, g_snap.cut, g_snap.fill, g_snap.max_grade * 100, g_snap.stakes.size());
    }
    ImGui::End();
}

// ------------------------------------------------------------------ keys
static void OnTick(uintptr_t site) {
    g_site = site;
    if (ml->KeyPressed(MOD, "panel")) { g_open = !g_open; ml->FreeMouse(MOD, g_open ? 1 : 0); }
    double p[3];
    if (ml->KeyPressed(MOD, "set start") && ml->PlayerPos(site, p)) {
        std::lock_guard<std::mutex> lk(g_mx);
        g_a = { p[0], p[2] }; g_has_a = true;
        ml->Toast("Road planner: inicio marcado");
    }
    if (ml->KeyPressed(MOD, "set end") && ml->PlayerPos(site, p)) {
        std::lock_guard<std::mutex> lk(g_mx);
        g_b = { p[0], p[2] }; g_has_b = true;
        ml->Toast("Road planner: fim marcado");
    }
    if (ml->KeyPressed(MOD, "plan")) { std::lock_guard<std::mutex> lk(g_mx); StartPlan(); }
}

BOOL WINAPI DllMain(HINSTANCE h, DWORD why, LPVOID) {
    if (why == DLL_PROCESS_DETACH) { g_quit = true; return TRUE; }
    if (why != DLL_PROCESS_ATTACH) return TRUE;
    DisableThreadLibraryCalls(h);
    if (!(ml = MLBind())) return TRUE;
    rp_params_default(&g_params);
    if (!ml->Subscribe(MOD, ML_TICK, (void*)&OnTick)) ml->Log(MOD, "sem o evento tick: teclas desligadas");
    if (!ml->Subscribe(MOD, ML_FRAME, (void*)&OnFrame)) ml->Log(MOD, "sem o evento frame: painel desligado");
    if (ml->version >= 4 && ml->luau) {
        lua = ml->luau;
        ml->LuauFunction(MOD, "roadplanner", "requests", &L_requests);
        ml->LuauFunction(MOD, "roadplanner", "supply", &L_supply);
        ml->LuauFunction(MOD, "roadplanner", "status", &L_status);
        ml->LuauFunction(MOD, "roadplanner", "stake_count", &L_stake_count);
        ml->LuauFunction(MOD, "roadplanner", "stake", &L_stake);
        ml->LuauFunction(MOD, "roadplanner", "width", &L_width);
    } else {
        ml->Log(MOD, "loader sem API Luau (precisa da 2.3.0+): nada vai amostrar o terreno");
    }
    std::thread(Worker).detach();
    ml->Log(MOD, "pronto");
    return TRUE;
}
