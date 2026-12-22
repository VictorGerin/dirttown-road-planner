// minimap.cpp - the mini map and the profile.
#include "state.h"
#include <algorithm>
#include <cmath>

// the mini map: overview hillshade, samples, preview coloured by cut / fill, points.
// edit: a click marks with the tool chosen; otherwise the left button drags the map
void DrawMiniMap(float side, bool edit) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 o = ImGui::GetCursorScreenPos();
    ImVec2 sz(side, side);
    ImGui::InvisibleButton("##minimap", sz, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
    bool hovered = ImGui::IsItemHovered();
    dl->AddRectFilled(o, ImVec2(o.x + side, o.y + side), IM_COL32(205, 195, 150, 255));
    dl->PushClipRect(o, ImVec2(o.x + side, o.y + side), true);

    // world <-> screen: the overview square fills the map at zoom 1; north up, as on the game's own map: north is -z, so +z goes down
    double view = g_ov.size / g_zoom;
    double vcx = g_ov.cx + g_panx, vcz = g_ov.cz + g_panz;
    float k = (float)(side / view);
    auto P = [&](double x, double z) { return ImVec2(o.x + side * 0.5f + (float)(x - vcx) * k, o.y + side * 0.5f + (float)(z - vcz) * k); };
    auto W = [&](ImVec2 s, double* x, double* z) { *x = vcx + (s.x - o.x - side * 0.5f) / k; *z = vcz + (s.y - o.y - side * 0.5f) / k; };

    // hillshade of the overview
    if (!g_ov.h.empty() && g_ov.nx > 0) {
        const int nx = g_ov.nx, nz = g_ov.nz;
        float span = g_ov.hi > g_ov.lo ? g_ov.hi - g_ov.lo : 1;
        // detail: every d-th point, d a power of two, so that at most ~256 squares cross the map
        int d = 1;
        while ((view / (g_ov.c * d)) > 256 && d < 64) d *= 2;
        double c = g_ov.c * d;
        // only the points on screen
        int i0 = (int)floor((vcx - view * 0.5 - g_ov.x0) / g_ov.c), i1 = (int)ceil((vcx + view * 0.5 - g_ov.x0) / g_ov.c);
        int j0 = (int)floor((vcz - view * 0.5 - g_ov.z0) / g_ov.c), j1 = (int)ceil((vcz + view * 0.5 - g_ov.z0) / g_ov.c);
        i0 = (std::max)(0, i0 / d * d); j0 = (std::max)(0, j0 / d * d);
        i1 = (std::min)(nx - 1, i1); j1 = (std::min)(nz - 1, j1);
        for (int j = j0; j <= j1; j += d)
            for (int i = i0; i <= i1; i += d) {
                float h, ha, hb;
                if (!g_ov.At(i, j, &h)) continue;                 // not read yet, or off the map
                float hx = (i + d < nx && g_ov.At(i + d, j, &ha)) ? ha - h : 0;
                float hz = (j + d < nz && g_ov.At(i, j + d, &hb)) ? hb - h : 0;
                float shade = 0.75f + 0.25f * (-hx - hz) / (float)c * 4.0f;
                shade = fminf(fmaxf(shade, 0.35f), 1.15f);
                float e = (h - g_ov.lo) / span;
                int r = (int)fminf(255, (95 + 120 * e) * shade), g = (int)fminf(255, (125 + 75 * e) * shade), b = (int)fminf(255, (75 + 45 * e) * shade);
                double x = g_ov.x0 + i * g_ov.c, z = g_ov.z0 + j * g_ov.c;   // the square's corner
                ImVec2 a = P(x, z), bq = P(x + c, z + c);
                dl->AddRectFilled(a, ImVec2(bq.x + 1, bq.y + 1), IM_COL32(r, g, b, 255));
            }
    }
    if (g_show_samples)
        for (size_t i = 0; i + 2 < g_snap.samples.size(); i += 3) {
            ImVec2 s = P(g_snap.samples[i], g_snap.samples[i + 1]);
            dl->AddRectFilled(s, ImVec2(s.x + 1.5f, s.y + 1.5f), IM_COL32(60, 60, 160, 110));
        }

    // the site's machines: a square and the name; the one you are in (at your place) in red
    if (g_show_pois) {
        std::vector<Poi> pois;
        { std::lock_guard<std::mutex> lk(g_poi_mx); pois = g_pois; }
        double me[3]; uintptr_t st = g_site.load();
        bool here = ml && ml->PlayerPos && st && ml->PlayerPos(st, me) != 0;
        const float r = 3.5f * paper::S();
        ImVec2 mouse = ImGui::GetIO().MousePos;
        for (const Poi& p : pois) {
            ImVec2 c = P(p.x, p.z);
            if (c.x < o.x || c.y < o.y || c.x > o.x + side || c.y > o.y + side) continue;
            bool mine = here && hypot(p.x - me[0], p.z - me[2]) < 2.0;
            ImU32 col = mine ? paper::kRed : IM_COL32(230, 160, 20, 255);
            dl->AddRectFilled(ImVec2(c.x - r, c.y - r), ImVec2(c.x + r, c.y + r), col);
            dl->AddRect(ImVec2(c.x - r, c.y - r), ImVec2(c.x + r, c.y + r), paper::kInk);
            bool over = fabsf(mouse.x - c.x) < r + 2 && fabsf(mouse.y - c.y) < r + 2;
            if (over || mine || g_zoom >= 2) dl->AddText(ImVec2(c.x + r + 2, c.y - r - 2), paper::kInk, p.name.c_str());
        }
    }

    // preview: path, coloured stake to stake by cut / fill
    const auto& st = g_snap.stakes;
    std::shared_ptr<const WorldPlan> w = World();
    if (w && w->posts.size() != st.size()) w.reset();      // the tick has not seen the new plan yet
    if (st.size() >= 2) {
        for (size_t i = 0; i + 1 < st.size(); i++)
            dl->AddLine(P(st[i].x, st[i].z), P(st[i + 1].x, st[i + 1].z), DeltaColour(0.5 * (st[i].delta + st[i + 1].delta)), 3.5f * paper::S());
        for (size_t i = 0; i < st.size(); i++) {
            bool done = w && w->posts[i].done;
            dl->AddCircleFilled(P(st[i].x, st[i].z), (done ? 3.2f : 1.8f) * paper::S(), done ? IM_COL32(40, 150, 40, 255) : paper::kInk);
        }
    } else {
        for (size_t i = 0; i + 1 < g_snap.path.size(); i++)
            dl->AddLine(P(g_snap.path[i].x, g_snap.path[i].z), P(g_snap.path[i + 1].x, g_snap.path[i + 1].z), IM_COL32(120, 120, 120, 200), 2.0f);
    }

    // suggestions
    int vi = 0;
    for (const Guide& g : g_marks.guides) {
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
    if (g_marks.has_a) { ImVec2 c = P(g_marks.a.x, g_marks.a.z); dl->AddCircleFilled(c, 6 * paper::S(), IM_COL32(30, 120, 30, 255)); dl->AddText(ImVec2(c.x + 7, c.y - 7), paper::kInk, "A"); }
    if (g_marks.has_b) { ImVec2 c = P(g_marks.b.x, g_marks.b.z); dl->AddCircleFilled(c, 6 * paper::S(), IM_COL32(170, 30, 30, 255)); dl->AddText(ImVec2(c.x + 7, c.y - 7), paper::kInk, "B"); }
    double me[3];
    uintptr_t site = g_site.load();
    if (site && ml->PlayerPos(site, me)) {
        ImVec2 c = P(me[0], me[2]);
        dl->AddCircle(c, 5 * paper::S(), IM_COL32(255, 255, 255, 255), 0, 2.0f);
        dl->AddCircleFilled(c, 2.5f * paper::S(), IM_COL32(0, 0, 0, 255));
        // arrow to the nearest stake with work left
        double bd = 0;
        int best = w ? NextStake(*w, me[0], me[2], &bd) : -1;
        if (best >= 0 && bd > 2.0) {
            ImVec2 t = P(st[best].x, st[best].z);
            float vx = t.x - c.x, vy = t.y - c.y, len = sqrtf(vx * vx + vy * vy);
            if (len > 1) {
                vx /= len; vy /= len;
                ImU32 col = IM_COL32(255, 200, 0, 255);
                dl->AddLine(c, t, col, 3.0f * paper::S());
                float a = 9 * paper::S();
                dl->AddTriangleFilled(t, ImVec2(t.x - vx * a - vy * a * 0.6f, t.y - vy * a + vx * a * 0.6f),
                                      ImVec2(t.x - vx * a + vy * a * 0.6f, t.y - vy * a - vx * a * 0.6f), col);
                char d[32]; snprintf(d, sizeof d, "E%d  %.0f m", best, bd);
                dl->AddText(ImVec2(t.x + 8, t.y + 4), paper::kInk, d);
            }
        }
    }

    // the cursor: coordinates and the tool's preview circle
    if (hovered) {
        ImVec2 m = ImGui::GetIO().MousePos;
        double x, z;
        W(m, &x, &z);
        if (edit && (g_tool == T_PREFER || g_tool == T_AVOID))
            dl->AddCircle(m, g_new_r * k, IM_COL32(0, 0, 0, 120), 0, 1.0f);
        char t[48];
        snprintf(t, sizeof t, "%.0f, %.0f", x, z);
        dl->AddText(ImVec2(o.x + 6, o.y + side - 20 * paper::S()), paper::kInk, t);

        if (edit && ImGui::IsItemClicked(ImGuiMouseButton_Left)) {
            switch (g_tool) {
                case T_START: SetStart(x, z); if (!g_marks.has_b) g_tool = T_END; break;
                case T_END: SetEnd(x, z); if (!g_marks.has_a) g_tool = T_START; break;
                case T_VIA: AddGuide(RP_GUIDE_VIA, x, z); break;
                case T_PREFER: AddGuide(RP_GUIDE_PREFER, x, z); break;
                case T_AVOID: AddGuide(RP_GUIDE_AVOID, x, z); break;
                case T_ERASE: EraseNearest(x, z, 20.0 / k + 40); break;
            }
        }
        if (edit && ImGui::IsItemClicked(ImGuiMouseButton_Right)) EraseNearest(x, z, 20.0 / k + 40);
        ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelY);   // the wheel zooms here, it does not scroll the panel
        float wheel = ImGui::GetIO().MouseWheel;
        if (wheel != 0) {                   // zoom around the cursor
            float most = fmaxf(16.0f, (float)(g_ov.size / (g_ov.c * 48)));   // up to ~48 ground points across
            float nz = fminf(fmaxf(g_zoom * (wheel > 0 ? 1.25f : 0.8f), 1.0f), most);
            double nview = g_ov.size / nz;
            g_panx = (float)(x - (m.x - o.x - side * 0.5f) * nview / side - g_ov.cx);
            g_panz = (float)(z - (m.y - o.y - side * 0.5f) * nview / side - g_ov.cz);
            g_zoom = nz;
        }
    }
    if ((hovered && ImGui::IsMouseDragging(ImGuiMouseButton_Middle)) || (!edit && ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left))) {
        ImVec2 d = ImGui::GetIO().MouseDelta;
        g_panx -= d.x / k; g_panz -= d.y / k;
    }
    dl->PopClipRect();
    dl->AddRect(o, ImVec2(o.x + side, o.y + side), paper::kRule);
}

void DrawProfile(ImVec2 size) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 o = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("##profile", size);
    dl->AddRect(o, ImVec2(o.x + size.x, o.y + size.y), paper::kRule);
    const auto& st = g_snap.stakes;
    if (st.size() < 2) return;
    double lo = 1e9, hi = -1e9;
    for (const rp_stake& s : st) { lo = fmin(lo, fmin(s.terrain, s.grade)); hi = fmax(hi, fmax(s.terrain, s.grade)); }
    for (const rp_ground& q : g_snap.ground) { lo = fmin(lo, q.h); hi = fmax(hi, q.h); }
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
        if (g_snap.ground.empty()) dl->AddLine(P(st[i].station, st[i].terrain), P(st[i + 1].station, st[i + 1].terrain), IM_COL32(120, 85, 40, 255), 1.5f);
        dl->AddLine(P(st[i].station, st[i].grade), P(st[i + 1].station, st[i + 1].grade), paper::kRed, 2.0f);
    }
    // the ground as read, bumps and all: in each pixel column from its lowest to its highest reading
    ImVec2 last(0, 0); bool any = false;
    for (size_t i = 0; i < g_snap.ground.size();) {
        ImVec2 top = P(g_snap.ground[i].station, g_snap.ground[i].h), low = top;
        float col = floorf(top.x);
        for (; i < g_snap.ground.size(); i++) {
            ImVec2 q = P(g_snap.ground[i].station, g_snap.ground[i].h);
            if (floorf(q.x) != col) break;
            top.y = fminf(top.y, q.y); low.y = fmaxf(low.y, q.y);
        }
        ImVec2 mid(top.x, 0.5f * (top.y + low.y));
        if (any) dl->AddLine(last, mid, IM_COL32(120, 85, 40, 255), 1.5f);
        if (low.y - top.y > 1) dl->AddLine(top, low, IM_COL32(120, 85, 40, 255), 1.5f);
        last = mid; any = true;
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
