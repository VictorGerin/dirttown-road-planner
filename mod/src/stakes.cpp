// stakes.cpp - the stakes, the road line and the arrow, drawn over the game's picture, and the work done so far.
#include "state.h"
#include "game_view.h"

#include <algorithm>

ImU32 DeltaColour(double d) {        // red cut, blue fill, green on grade
    double a = fmin(fabs(d) / 2.0, 1.0);
    if (fabs(d) < 0.1) return IM_COL32(40, 150, 40, 255);
    if (d < 0) return IM_COL32(150 + (int)(100 * a), 60 - (int)(40 * a), 40, 255);
    return IM_COL32(40, 90 - (int)(40 * a), 150 + (int)(100 * a), 255);
}

// 10 times a second: the stakes and flags to draw, with the ground as it is now (it changes while you dig)
std::shared_ptr<const WorldPlan> World() { std::lock_guard<std::mutex> lk(g_world_mx); return g_world; }

int NextStake(const WorldPlan& w, double x, double z, double* dist) {
    int best = -1; double bd = 1e18;
    for (size_t i = 0; i < w.posts.size(); i++) {
        double d = hypot(w.posts[i].x - x, w.posts[i].z - z);
        if (!w.posts[i].done && d < bd) { bd = d; best = (int)i; }
    }
    if (dist) *dist = bd;
    return best;
}

void BuildWorld(uintptr_t site) {
    static ULONGLONG last = 0;
    ULONGLONG now = GetTickCount64();
    double me[3];
    if (now - last < 100 || !ml->PlayerPos(site, me)) return;
    std::unique_lock<std::mutex> lk(g_mx, std::try_to_lock);
    if (!lk.owns_lock()) return;
    last = now;
    auto w = std::make_shared<WorldPlan>();
    auto flag = [&](int kind, double x, double z, double radius, const Level& lv) {
        double h;
        ground::Read r = ground::Height(site, x, z, &h);
        if (r == ground::FAIL || r == ground::OUTSIDE) h = me[1];
        w->flags.push_back({ kind, x, z, h, radius, lv.fixed ? lv.h : h, r == ground::GOOD || r == ground::STALE });
    };
    w->half = g_params.road_width * 0.5;
    if (g_snap.done) {
        const auto& st = g_snap.stakes;
        w->posts.reserve(st.size());
        for (size_t i = 0; i < st.size(); i++) {
            const rp_stake &a = st[i ? i - 1 : 0], &b = st[i + 1 < st.size() ? i + 1 : i];
            double dx = b.x - a.x, dz = b.z - a.z, l = hypot(dx, dz);
            if (l < 1e-6) { dx = 1; dz = 0; l = 1; }
            double h;
            ground::Read r = ground::Height(site, st[i].x, st[i].z, &h);
            bool read = r == ground::GOOD || r == ground::STALE;
            if (!read) h = st[i].terrain;
            bool done = read && fabs(st[i].grade - h) <= ON_GRADE;
            w->live |= read;
            w->done += done;
            w->posts.push_back({ st[i].x, st[i].z, h, st[i].grade, -dz / l, dx / l, done });
        }
    }
    if (g_marks.has_a) flag(-2, g_marks.a.x, g_marks.a.z, 0, g_marks.la);
    if (g_marks.has_b) flag(-1, g_marks.b.x, g_marks.b.z, 0, g_marks.lb);
    for (const Guide& q : g_marks.guides) flag(q.kind % 3, q.x, q.z, q.r, q.lv);
    lk.unlock();
    std::lock_guard<std::mutex> lw(g_world_mx);
    g_world = w;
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
void DeltaText(double d, char* t, size_t n) {
    if (d > 0.05) snprintf(t, n, "aterro %.2f m", d);
    else if (d < -0.05) snprintf(t, n, "corte %.2f m", -d);
    else snprintf(t, n, "no greide");
}

void DrawWorld(uintptr_t site) {
    std::shared_ptr<const WorldPlan> w = World();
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
    double bd;
    const int best = NextStake(*w, me[0], me[2], &bd);
    for (size_t i = 0; i < ps.size(); i++) {
        double d = dist(ps[i].x, ps[i].z);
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
            if (p.done) snprintf(dt, sizeof dt, "pronta"); else DeltaText(delta, dt, sizeof dt);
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
        const double up = f.grade - f.ground, top = fmax(f.ground, f.grade) + 4;
        Line3(dl, v, f.x, fmin(f.ground, f.grade), f.z, f.x, top, f.z, cols[k], 3 * S);
        if (fabs(up) >= 0.05) {                    // a cross where the road will be
            Line3(dl, v, f.x - 1.5, f.grade, f.z, f.x + 1.5, f.grade, f.z, cols[k], 4 * S);
            Line3(dl, v, f.x, f.grade, f.z - 1.5, f.x, f.grade, f.z + 1.5, cols[k], 4 * S);
        }
        float sx, sy;
        if (!v.Point(f.x, top, f.z, &sx, &sy)) continue;
        char t[96];
        if (fabs(up) >= 0.05) snprintf(t, sizeof t, "%s  %.0f m   estrada %.1f m %s do chao", names[k], d, fabs(up), up > 0 ? "acima" : "abaixo");
        else snprintf(t, sizeof t, "%s  %.0f m", names[k], d);
        Tag(dl, ImVec2(sx, sy), t, cols[k], 14);
    }
    // the arrow: turns with the view, points to the nearest stake with work left
    if (ps.empty()) return;
    char dt[32], t[96];
    ImVec2 c(scr.x * 0.5f, fmaxf(ml->NoticeBottom(), 0.0f) + 70 * S);
    if (best < 0) {
        snprintf(t, sizeof t, "ESTRADA PRONTA: %d estacas na altura", w->done);
        Tag(dl, ImVec2(c.x, c.y + 14 * S), t, IM_COL32(40, 150, 40, 255), 18);
        return;
    }
    const WorldPlan::Post& n = ps[(size_t)best];
    DeltaText(n.grade - n.ground, dt, sizeof dt);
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
