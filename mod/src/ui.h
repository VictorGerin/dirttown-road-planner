// ui.h - the panel's widgets: every width comes from the room there is, so nothing leaves the sheet.
//
// The sheet's padding and the player's screen decide the room; a fixed width does not know them. Buttons share a row
// when their text fits and go to the next line when it does not. g_misfit counts text wider than its place: the
// layout test (tests/test_panel.cpp) wants it at 0 for every screen size it tries.
#pragma once
#include "paper.h"

namespace ui {
inline int g_misfit = 0;

inline float Avail() { return ImGui::GetContentRegionAvail().x; }
inline float Gap() { return std::floor(6 * paper::S()); }

// a button w wide; text too long for it is written smaller
// widest: the widest button of its row, so the row has one text size
inline bool Button(const char* label, float w, bool selected = false, float widest = 0) {
    float size = paper::kCaps, need = fmaxf(widest, paper::ButtonW(label));
    if (need > w) size = fmaxf(size * w / need * 0.98f, 9.0f);
    if (paper::ButtonW(label, size) - 20 * paper::S() > w) g_misfit++;
    return paper::Button(label, ImVec2(w, 0), selected, size);
}
inline bool Wide(const char* label, bool selected = false) { return Button(label, Avail(), selected); }

// n buttons of one width, as many in a row as fit; returns the one clicked, or -1
inline int GridN(const char* const* labels, int n, int selected = -1) {
    float widest = 0, full = Avail(), gap = Gap();
    for (int i = 0; i < n; i++) widest = fmaxf(widest, paper::ButtonW(labels[i]));
    int cols = (int)((full + gap) / (widest * 0.8f + gap));   // a little smaller text is better than one more row
    cols = cols < 1 ? 1 : cols > n ? n : cols;
    int rows = (n + cols - 1) / cols;
    cols = (n + rows - 1) / rows;                  // 6 in 2 rows: 3 + 3, not 5 + 1
    float w = std::floor((full - gap * (cols - 1)) / cols);
    int hit = -1;
    for (int i = 0; i < n; i++) {
        if (i % cols) ImGui::SameLine(0, gap);
        if (Button(labels[i], w, i == selected, widest)) hit = i;
    }
    return hit;
}
template <int N> int Grid(const char* const (&labels)[N], int selected = -1) { return GridN(labels, N, selected); }

inline bool Slider(const char* id, const char* label, float* v, float lo, float hi, const char* fmt) {
    char val[32]; snprintf(val, sizeof val, fmt, hi);
    float lw, vw;
    { paper::Font f(paper::fLabel, paper::kLabel * 0.95f); lw = ImGui::CalcTextSize(label).x; }
    { paper::Font f(paper::fMonoBold, paper::kMono * 0.95f); vw = ImGui::CalcTextSize(val).x; }
    if (lw + vw + 8 * paper::S() > Avail()) g_misfit++;
    return paper::Slider(id, label, v, lo, hi, fmt);
}

// a line of text, broken at the sheet's edge
inline void Text(const char* fmt, ...) {
    char t[400];
    va_list a; va_start(a, fmt); vsnprintf(t, sizeof t, fmt, a); va_end(a);
    ImGui::PushTextWrapPos(0);
    ImGui::TextUnformatted(t);
    ImGui::PopTextWrapPos();
}

// a part that opens and closes
inline bool Fold(const char* label, const char* id, bool* open) {
    char t[96]; snprintf(t, sizeof t, "%s  %s###%s", *open ? "-" : "+", label, id);
    if (Wide(t)) *open = !*open;
    return *open;
}
}  // namespace ui
