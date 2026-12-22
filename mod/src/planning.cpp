// planning.cpp - the marks, the planner and the thread that runs its heavy steps.
#include "state.h"
#include "game_view.h"
#include <cmath>
#include <algorithm>

static void TakeSnapshot() {
    const rp_result* r = rp_route_result(g_rt);
    g_snap.path.assign(r->path, r->path + (r->path ? r->path_count : 0));
    g_snap.stakes.assign(r->stakes, r->stakes + (r->stakes ? r->stake_count : 0));
    g_snap.ground.assign(r->ground, r->ground + (r->ground && rp_route_status(g_rt) == RP_DONE ? r->ground_count : 0));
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
    g_snap.length = r->length; g_snap.cut = r->cut; g_snap.fill = r->fill; g_snap.side = r->side; g_snap.max_grade = r->max_grade; g_snap.radius = r->radius;
    g_snap.missing = r->missing; g_snap.missing_back = r->missing_back;
    g_snap.off_mark = r->off_mark; g_snap.off_at = r->off_at;
    g_snap.short_at = -1;
    double worst = 0;
    g_snap.deep_cut = g_snap.deep_fill = 0; g_snap.cut_at = g_snap.fill_at = -1;
    for (int i = 0; i < (int)g_snap.stakes.size(); i++) {
        double d = g_snap.stakes[i].worst, x = g_snap.stakes[i].x, z = g_snap.stakes[i].z;
        if (g_has_land) g_snap.edge = fmin(g_snap.edge, fmin(fmin(x - g_land[0], g_land[2] - x), fmin(z - g_land[1], g_land[3] - z)) - 0.5 * g_params.road_width);
        if (-d > g_snap.deep_cut) { g_snap.deep_cut = -d; g_snap.cut_at = i; }
        if (d > g_snap.deep_fill) { g_snap.deep_fill = d; g_snap.fill_at = i; }
        if (g_snap.stakes[i].spare < worst) { worst = g_snap.stakes[i].spare; g_snap.short_at = i; }
    }
    g_snap.total_samples = r->samples; g_snap.reexpansions = r->reexpansions;
    g_snap.done = rp_route_status(g_rt) == RP_DONE;
}

void StartPlan() {
    if (!g_marks.has_a || !g_marks.has_b) { snprintf(g_status, sizeof g_status, "marque o inicio e o fim primeiro"); return; }
    if (g_seed_random) g_seed = (GetTickCount64() * 2654435761ull) % 1000000ull + 1;
    if (g_rt) rp_route_destroy(g_rt);
    rp_params p = g_params;
    rp_params_balance(&p, g_balance);
    p.seed = g_seed;
    p.fix_start = g_marks.la.fixed; p.h_start = g_marks.la.h;
    p.fix_end = g_marks.lb.fixed; p.h_end = g_marks.lb.h;
    p.has_area = g_has_land;
    if (g_has_land) p.ground_step = fmax(g_land_cell, 0.1);
    p.area_x0 = g_land[0]; p.area_z0 = g_land[1]; p.area_x1 = g_land[2]; p.area_z1 = g_land[3];
    std::vector<rp_guide> gs;
    for (const Guide& g : g_marks.guides) gs.push_back(rp_guide{ g.kind, g.x, g.z, g.r, g.s, g.lv.fixed, g.lv.h });
    g_rt = rp_route_create(&p, g_marks.a, g_marks.b, gs.data(), (int)gs.size());
    if (g_snap.done) g_before = { true, g_snap.length, g_snap.cut, g_snap.fill, g_snap.max_grade, g_snap.deep_cut };
    g_snap = Snapshot{};
    g_snap.seed = g_seed;
    g_plan_rev = g_rev;
    snprintf(g_status, sizeof g_status, "%s", g_rt ? rp_route_text(g_rt) : "sem memoria");
    g_cv.notify_all();
}

// a grid over x0..x1, z0..z1 at the finest point size (a power of two of `fine`) that fits Overview::kMaxCells
static void StartGrid(double x0, double z0, double x1, double z1, double fine, bool whole) {
    double w = fmax(x1 - x0, fine), d = fmax(z1 - z0, fine), c = fine;
    while ((w / c + 1) * (d / c + 1) > Overview::kMaxCells) c *= 2;
    g_ov.nx = (int)ceil(w / c); g_ov.nz = (int)ceil(d / c);
    g_ov.x0 = x0; g_ov.z0 = z0; g_ov.c = c;
    g_ov.cx = x0 + g_ov.nx * c * 0.5; g_ov.cz = z0 + g_ov.nz * c * 0.5;
    g_ov.size = fmax(g_ov.nx, g_ov.nz) * c;
    g_ov.total = g_ov.pending = g_ov.nx * g_ov.nz;
    g_ov.h.assign(g_ov.total, 0.0f);
    g_ov.have.assign(g_ov.total, 0);
    g_ov.step = 64; g_ov.rr = 0;
    g_ov.active = true; g_ov.whole = whole;
    g_ov.lo = 1e9f; g_ov.hi = -1e9f;
}

void StartOverview(double cx, double cz, double size) {
    StartGrid(cx - size * 0.5, cz - size * 0.5, cx + size * 0.5, cz + size * 0.5, size / 256, false);
}

bool StartWholeMap(uintptr_t site) {
    double a[4], cell;
    if (!site || !ground::Area(site, a, &cell) || cell <= 0 || a[2] <= a[0] || a[3] <= a[1]) return false;
    StartGrid(a[0], a[1], a[2], a[3], cell, true);
    return true;
}

// ------------------------------------------------------------------ marks
void PushUndo() {
    g_undo.push_back(g_marks);
    if (g_undo.size() > 50) g_undo.erase(g_undo.begin());
    g_rev++;
}

bool Undo() {
    if (g_undo.empty()) return false;
    g_marks = g_undo.back();
    g_undo.pop_back();
    g_rev++;
    return true;
}

void SetStart(double x, double z) { PushUndo(); g_marks.a = { x, z }; g_marks.la = {}; g_marks.has_a = true; }
void SetEnd(double x, double z) { PushUndo(); g_marks.b = { x, z }; g_marks.lb = {}; g_marks.has_b = true; }

const char* MarkNext(double x, double z) {
    if (g_marks.has_a && g_marks.has_b) {          // both are there: a new road starts here
        SetStart(x, z);
        g_marks.has_b = false;
        return "novo inicio marcado: agora marque o fim";
    }
    if (g_marks.has_a) { SetEnd(x, z); return "fim marcado: agora planeje"; }
    SetStart(x, z);
    return g_marks.has_b ? "inicio marcado: agora planeje" : "inicio marcado: agora va ate o fim e marque";
}

void AddGuide(int kind, double x, double z) {
    PushUndo();
    Guide g{ kind, x, z, kind == 0 ? 0.0 : (double)g_new_r, 0.0 };
    if (kind == RP_GUIDE_PREFER) g.s = g_new_s;
    if (kind == RP_GUIDE_AVOID) g.s = g_new_forbid ? 0.0 : g_new_s * 5.0;
    g_marks.guides.push_back(g);
}

bool EraseNearest(double x, double z, double maxd) {
    const auto& gs = g_marks.guides;
    int best = -1; double bd = maxd;
    for (size_t i = 0; i < gs.size(); i++) {
        double d = hypot(gs[i].x - x, gs[i].z - z);
        if (d < bd) { bd = d; best = (int)i; }
    }
    if (best < 0) return false;
    PushUndo();
    g_marks.guides.erase(g_marks.guides.begin() + best);
    return true;
}

void ClearGuides() {
    if (g_marks.guides.empty()) return;
    PushUndo();
    g_marks.guides.clear();
}

void SwapEnds() {
    if (!g_marks.has_a || !g_marks.has_b) return;
    PushUndo();
    std::swap(g_marks.a, g_marks.b);
    std::swap(g_marks.la, g_marks.lb);
    std::reverse(g_marks.guides.begin(), g_marks.guides.end());   // the points to pass through, in the new order
}

// worker: runs rp_route_step (A*, grade) and file work off the game's threads
static bool SettingsChanged() {
    static rp_params p = g_params; static float bal = g_balance; static bool again = g_auto;
    if (!memcmp(&p, &g_params, sizeof p) && bal == g_balance && again == g_auto) return false;
    p = g_params; bal = g_balance; again = g_auto;
    return true;
}

void Worker() {
    ULONGLONG save_at = 0;
    std::unique_lock<std::mutex> lk(g_mx);
    while (!g_quit) {
        g_cv.wait_for(lk, std::chrono::milliseconds(50));
        if (SettingsChanged()) save_at = GetTickCount64() + 1500;      // once, after the slider stops
        if (save_at && GetTickCount64() > save_at) { SaveSettings(); save_at = 0; }
        if (g_io == 1) { SaveProject(); g_io = 0; }
        if (g_io == 2) { LoadProject(); g_io = 0; }
        if (!g_rt || rp_route_status(g_rt) != RP_READY) continue;
        rp_route_step(g_rt);             // holds the lock
        TakeSnapshot();
        snprintf(g_status, sizeof g_status, "%s", rp_route_text(g_rt));
        g_progress = (float)rp_route_progress(g_rt);
        if (rp_route_status(g_rt) == RP_DONE) {
            ml->Toast("Road planner: tracado pronto, siga a seta");
            if (!g_open) g_step = S_BUILD;   // planned on foot: the panel opens where the work is
        }
        if (rp_route_status(g_rt) == RP_FAILED) ml->Toast("Road planner: falhou (veja o painel)");
    }
}
