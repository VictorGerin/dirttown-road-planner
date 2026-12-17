// game_view.cpp - see game_view.h
#include "game_view.h"
#include <cmath>
#include <cstring>

// ------------------------------------------------------------------ ground (build 25c710534b58)
namespace ground {
static const MLApi* g_ml = nullptr;
static uint8_t* g_base = nullptr;

static const char* const BUILD = "25c710534b58";
static const uint32_t F_HEIGHT = 0xCBD930;      // float (site, float x, float z)
static const uint32_t F_HEIGHT_FN = 0xECEB20;   // the wrapper machines get: only checked, it jumps to F_HEIGHT
static const uint32_t F_MAT_ID = 0xEDB090;      // void (int out[4], site**, double pos[4])
static const uint32_t F_MAT_NAME = 0xED8F10;    // void (string* out, site**, int* id)
// the ground grid in the site
static const uint32_t S_RECT = 0x2C58;          // int x0, z0, width, depth (cells)
static const uint32_t S_CELL = 0x3A54;          // float, metres
static const uint32_t S_GRID = 0x3A44;          // int width, depth (cells), pages in a row (a page is 32 x 32 cells)
static const uint32_t S_ORIGIN = 0x3A64;        // int x, z (cells)
static const uint32_t S_HAVE = 0x41C0, S_WANT = 0x41D8;   // uint32_t* per page: the version at hand, the newest one

static bool Same(uint32_t rva, const uint8_t* b, size_t n) {
    __try { return memcmp(g_base + rva, b, n) == 0; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

bool Init(const MLApi* ml) {
    g_base = nullptr;
    if (!ml || ml->version < 3 || !ml->game_id || strcmp(ml->game_id, BUILD)) return false;
    g_ml = ml; g_base = ml->game;
    static const uint8_t wrap[] = { 0x48, 0x8b, 0x09, 0xc4, 0xc1, 0x7a, 0x10, 0x10, 0xc5, 0xfa, 0x10, 0x0a, 0xe9, 0xff, 0xed, 0xde, 0xff };
    static const uint8_t height[] = { 0xc5, 0xd8, 0x57, 0xe4, 0x44, 0x8b, 0x81, 0x58, 0x2c, 0x00, 0x00, 0xc5, 0xfa, 0x10, 0x99, 0x54, 0x3a };
    static const uint8_t id[] = { 0x57, 0x56, 0x53, 0x48, 0x81, 0xec, 0xa0, 0x00, 0x00, 0x00, 0xc5, 0xf8, 0x11, 0x74, 0x24, 0x70 };
    static const uint8_t name[] = { 0x48, 0x83, 0xec, 0x48, 0x48, 0x8b, 0x02, 0x48, 0x8b, 0x90, 0xd8, 0x31, 0x00, 0x00 };
    if (!Same(F_HEIGHT_FN, wrap, sizeof wrap) || !Same(F_HEIGHT, height, sizeof height) ||
        !Same(F_MAT_ID, id, sizeof id) || !Same(F_MAT_NAME, name, sizeof name)) g_base = nullptr;
    return g_base != nullptr;
}
bool Ready() { return g_base != nullptr; }

Read Height(uintptr_t site, double x, double z, double* h) {
    if (!g_base || !site) return FAIL;
    __try {
        const int* rect = (const int*)(site + S_RECT);
        const int* grid = (const int*)(site + S_GRID);
        const int* org = (const int*)(site + S_ORIGIN);
        float cell = *(const float*)(site + S_CELL);
        if (!(cell > 0.01f && cell < 16) || rect[2] <= 0 || rect[3] <= 0 || grid[0] <= 0 || grid[1] <= 0 || grid[2] <= 0) return FAIL;
        float v = ((float (*)(uintptr_t, float, float))(g_base + F_HEIGHT))(site, (float)x, (float)z);   // a stale page is asked for, too
        if (!std::isfinite(v)) return FAIL;
        *h = v;
        double cx = floor(x / cell), cz = floor(z / cell);
        if (cx < rect[0] || cz < rect[1] || cx >= (double)rect[0] + rect[2] || cz >= (double)rect[1] + rect[3]) return OUTSIDE;
        int gx = (int)cx - org[0], gz = (int)cz - org[1];
        if (gx < 0 || gz < 0 || gx >= grid[0] || gz >= grid[1]) return OUTSIDE;
        const uint32_t* have = *(const uint32_t* const*)(site + S_HAVE);
        const uint32_t* want = *(const uint32_t* const*)(site + S_WANT);
        size_t page = (size_t)(gz >> 5) * (size_t)grid[2] + (size_t)(gx >> 5);
        return have[page] < want[page] ? STALE : GOOD;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return FAIL; }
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
        ((void (*)(int*, uintptr_t*, double*))(g_base + F_MAT_ID))(out, store, pos);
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
        ((void (*)(GStr*, uintptr_t*, int*))(g_base + F_MAT_NAME))(&s, store, &id);
        if (!s.p || s.len >= n) return false;
        memcpy(name, s.p, (size_t)s.len); name[s.len] = 0;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

double Soil(uintptr_t site, double x, double h, double z) {
    static const int N = 256;
    static double factor[N];                    // by material id, 0 = not asked yet
    static uintptr_t of_site = 0;
    if (!g_base) return 1.0;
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

// ------------------------------------------------------------------ camera (build 25c710534b58)
// The site keeps the view the game draws with at a fixed place; the game's own matrix code (0xE5EA0, 0xE6150) reads
// it there: eye (3 doubles), then floats: yaw, pitch, vertical field of view in degrees, roll, near, far.
namespace camera {
static const uint32_t S_VIEW = 0x34EC0;
static const uint32_t F_VIEW_SET = 0x9097F6;    // lea rax, [r12 + 34EC0h] in the main loop: r12 is the site
static uint8_t* g_base = nullptr;

bool Init(const MLApi* ml) {
    g_base = nullptr;
    if (!ml || ml->version < 3 || !ml->game_id || strcmp(ml->game_id, ground::BUILD)) return false;
    static const uint8_t lea[] = { 0x49, 0x8d, 0x84, 0x24, 0xc0, 0x4e, 0x03, 0x00 };
    __try { if (!memcmp(ml->game + F_VIEW_SET, lea, sizeof lea)) g_base = ml->game; } __except (EXCEPTION_EXECUTE_HANDLER) {}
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
