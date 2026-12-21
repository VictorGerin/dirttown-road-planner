// game_view.cpp - see game_view.h
#include "game_view.h"
#include <cmath>
#include <cstring>

// ------------------------------------------------------------------ ground (builds in BUILDS)
namespace ground {
static const MLApi* g_ml = nullptr;
static uint8_t* g_base = nullptr;

struct Build {
    const char* id;
    uint32_t height;            // float (site, float x, float z)
    uint32_t height_fn;         // the wrapper machines get: only checked, it jumps to height
    uint32_t mat_id;            // void (int out[4], site**, double pos[4]); 0: not known on this build (soil 1.0)
    uint32_t mat_name;          // void (string* out, site**, int* id)
    // the ground grid in the site
    uint32_t rect;              // int x0, z0, width, depth (cells)
    uint32_t cell;              // float, metres
    uint32_t grid;              // int width, depth (cells), pages in a row (a page is 32 x 32 cells)
    uint32_t origin;            // int x, z (cells)
    uint32_t have, want;        // uint32_t* per page: the version at hand, the newest one
    uint8_t wrap[17], fn[17], idb[16], nameb[14];
    uint32_t view, view_set;    // camera: site + view; view_set: the main loop's lea of it (checked)
    uint8_t lea[8]; size_t lea_n;
};
static const Build BUILDS[] = {
    { "25c710534b58", 0xCBD930, 0xECEB20, 0xEDB090, 0xED8F10, 0x2C58, 0x3A54, 0x3A44, 0x3A64, 0x41C0, 0x41D8,
      { 0x48, 0x8b, 0x09, 0xc4, 0xc1, 0x7a, 0x10, 0x10, 0xc5, 0xfa, 0x10, 0x0a, 0xe9, 0xff, 0xed, 0xde, 0xff },
      { 0xc5, 0xd8, 0x57, 0xe4, 0x44, 0x8b, 0x81, 0x58, 0x2c, 0x00, 0x00, 0xc5, 0xfa, 0x10, 0x99, 0x54, 0x3a },
      { 0x57, 0x56, 0x53, 0x48, 0x81, 0xec, 0xa0, 0x00, 0x00, 0x00, 0xc5, 0xf8, 0x11, 0x74, 0x24, 0x70 },
      { 0x48, 0x83, 0xec, 0x48, 0x48, 0x8b, 0x02, 0x48, 0x8b, 0x90, 0xd8, 0x31, 0x00, 0x00 },
      0x34EC0, 0x9097F6, { 0x49, 0x8d, 0x84, 0x24, 0xc0, 0x4e, 0x03, 0x00 }, 8 },
    // public 8bc760ee0dcf: the site's ground fields moved by -0x38/-0x30, the page versions by +0x10; the site is in
    // r14 in the main loop. The material functions are not found yet: the soil factor is 1.0 there.
    { "8bc760ee0dcf", 0xD19D00, 0xF29E00, 0, 0, 0x2C20, 0x3A24, 0x3A14, 0x3A34, 0x41D0, 0x41E8,
      { 0x48, 0x8b, 0x09, 0xc4, 0xc1, 0x7a, 0x10, 0x10, 0xc5, 0xfa, 0x10, 0x0a, 0xe9, 0xef, 0xfe, 0xde, 0xff },
      { 0xc5, 0xe0, 0x57, 0xdb, 0x44, 0x8b, 0x81, 0x20, 0x2c, 0x00, 0x00, 0xc5, 0xfa, 0x10, 0xa1, 0x24, 0x3a },
      {}, {},
      0x35CC0, 0x96BB13, { 0x49, 0x8d, 0x86, 0xc0, 0x5c, 0x03, 0x00 }, 7 },
};
static const Build* g_b = nullptr;
const Build* Known(const MLApi* ml) {
    if (!ml || ml->version < 3 || !ml->game_id) return nullptr;
    for (auto& b : BUILDS) if (!strcmp(ml->game_id, b.id)) return &b;
    return nullptr;
}

static bool Same(uint32_t rva, const uint8_t* b, size_t n) {
    __try { return memcmp(g_base + rva, b, n) == 0; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

bool Init(const MLApi* ml) {
    g_base = nullptr; g_b = Known(ml);
    if (!g_b) return false;
    g_ml = ml; g_base = ml->game;
    if (!Same(g_b->height_fn, g_b->wrap, sizeof g_b->wrap) || !Same(g_b->height, g_b->fn, sizeof g_b->fn)) g_base = nullptr;
    else if (g_b->mat_id && (!Same(g_b->mat_id, g_b->idb, sizeof g_b->idb) || !Same(g_b->mat_name, g_b->nameb, sizeof g_b->nameb))) g_base = nullptr;
    return g_base != nullptr;
}
bool Ready() { return g_base != nullptr; }

Read Height(uintptr_t site, double x, double z, double* h) {
    if (!g_base || !site) return FAIL;
    __try {
        const int* rect = (const int*)(site + g_b->rect);
        const int* grid = (const int*)(site + g_b->grid);
        const int* org = (const int*)(site + g_b->origin);
        float cell = *(const float*)(site + g_b->cell);
        if (!(cell > 0.01f && cell < 16) || rect[2] <= 0 || rect[3] <= 0 || grid[0] <= 0 || grid[1] <= 0 || grid[2] <= 0) return FAIL;
        float v = ((float (*)(uintptr_t, float, float))(g_base + g_b->height))(site, (float)x, (float)z);   // a stale page is asked for, too
        if (!std::isfinite(v)) return FAIL;
        *h = v;
        double cx = floor(x / cell), cz = floor(z / cell);
        if (cx < rect[0] || cz < rect[1] || cx >= (double)rect[0] + rect[2] || cz >= (double)rect[1] + rect[3]) return OUTSIDE;
        int gx = (int)cx - org[0], gz = (int)cz - org[1];
        if (gx < 0 || gz < 0 || gx >= grid[0] || gz >= grid[1]) return OUTSIDE;
        const uint32_t* have = *(const uint32_t* const*)(site + g_b->have);
        const uint32_t* want = *(const uint32_t* const*)(site + g_b->want);
        size_t page = (size_t)(gz >> 5) * (size_t)grid[2] + (size_t)(gx >> 5);
        return have[page] < want[page] ? STALE : GOOD;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return FAIL; }
}

bool Area(uintptr_t site, double out[4], double* size) {
    if (!g_base || !site) return false;
    __try {
        const int* rect = (const int*)(site + g_b->rect);
        const int* grid = (const int*)(site + g_b->grid);
        const int* org = (const int*)(site + g_b->origin);
        float cell = *(const float*)(site + g_b->cell);
        if (!(cell > 0.01f && cell < 16) || rect[2] <= 0 || rect[3] <= 0 || grid[0] <= 0 || grid[1] <= 0) return false;
        *size = cell;
        for (int k = 0; k < 2; k++) {
            out[k] = fmax((double)rect[k], (double)org[k]) * cell;
            out[k + 2] = fmin((double)rect[k] + rect[k + 2], (double)org[k] + grid[k]) * cell;
        }
        return out[2] > out[0] && out[3] > out[1];
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

// names other than dirt and mud are guesses (the same table as in road_planner.luau); the log says what the map has
static double FactorOf(const char* n) {
    static const struct { const char* name; double f; } T[] = {
        { "dirt", 1.0 }, { "gravel", 0.8 }, { "sand", 1.2 }, { "clay", 1.4 }, { "mud", 2.5 }, { "rock", 3.0 }, { "stone", 3.0 },
    };
    for (auto& t : T) if (!strcmp(n, t.name)) return t.f;
    return 1.0;
}

static bool MaterialId(uintptr_t site, double x, double y, double z, int* id) {
    __try {
        alignas(32) double pos[4] = { x, y, z, 0 };
        alignas(16) int out[16] = {};
        uintptr_t store[2] = { site, 0 };
        ((void (*)(int*, uintptr_t*, double*))(g_base + g_b->mat_id))(out, store, pos);
        *id = out[0];
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
static bool MaterialName(uintptr_t site, int id, char* name, size_t n) {
    struct GStr { char* p; uint64_t len; char buf[16]; };
    name[0] = 0;
    __try {
        alignas(16) GStr s{};
        uintptr_t store[2] = { site, 0 };
        ((void (*)(GStr*, uintptr_t*, int*))(g_base + g_b->mat_name))(&s, store, &id);
        if (!s.p || s.len >= n) return false;
        memcpy(name, s.p, (size_t)s.len); name[s.len] = 0;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

double Soil(uintptr_t site, double x, double h, double z) {
    static const int N = 256;
    static double factor[N];                    // by material id, 0 = not asked yet
    static uintptr_t of_site = 0;
    if (!g_base || !g_b->mat_id) return 1.0;
    if (of_site != site) { of_site = site; memset(factor, 0, sizeof factor); }
    int id = -1;
    if (!MaterialId(site, x, h - 0.2, z, &id) || id < 0 || id >= N) return 1.0;
    if (factor[id] == 0) {
        char name[64];
        MaterialName(site, id, name, sizeof name);
        factor[id] = FactorOf(name);
        g_ml->Log("road_planner", "solo: material %d = '%s', custo %.1f", id, name, factor[id]);
    }
    return factor[id];
}
}  // namespace ground

// ------------------------------------------------------------------ camera (builds in ground::BUILDS)
// The site keeps the view the game draws with at a fixed place; the game's own matrix code (25c710534b58: 0xE5EA0,
// 0xE6150) reads it there: eye (3 doubles), then floats: yaw, pitch, vertical field of view in degrees, roll, near, far.
namespace camera {
static uint32_t S_VIEW = 0;
static uint8_t* g_base = nullptr;

bool Init(const MLApi* ml) {
    g_base = nullptr;
    const ground::Build* b = ground::Known(ml);
    if (!b) return false;
    __try { if (!memcmp(ml->game + b->view_set, b->lea, b->lea_n)) { g_base = ml->game; S_VIEW = b->view; } } __except (EXCEPTION_EXECUTE_HANDLER) {}
    return g_base != nullptr;
}

bool Get(uintptr_t site, ViewCam* out) {
    if (!g_base || !site) return false;
    double e[3]; float f[6];
    __try {
        memcpy(e, (const void*)(site + S_VIEW), sizeof e);
        memcpy(f, (const void*)(site + S_VIEW + 0x20), sizeof f);
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    for (double v : e) if (!(fabs(v) < 1e6)) return false;
    if (!(fabs(f[0]) < 100 && fabs(f[1]) < 1.6 && f[2] > 5 && f[2] < 170 && fabs(f[3]) < 7)) return false;
    *out = ViewFrom(e, f[0], f[1], f[2], f[3]);
    return true;
}
}  // namespace camera
