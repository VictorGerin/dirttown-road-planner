// machines.cpp - the site's machines for the mini map, read in place (no script, no cart). Main thread (ML_TICK).
// The list and the position slot are per build (from the Mod Loader's kit table); any other build: no machines.
#include "state.h"
#include <cmath>
#include <cstring>

namespace {
struct Build { const char* id; uint32_t list; bool count_list; int pos_slot; };
const Build BUILDS[] = {
    { "8bc760ee0dcf", 0x15760, true, 30 },   // list {data, count, capacity}, position: vtable slot 30
};
const Build* g_b = nullptr;
bool g_checked = false;

int Count(uintptr_t s, uintptr_t* data) {
    __try {
        uintptr_t b = *(uintptr_t*)(s + g_b->list), e = *(uintptr_t*)(s + g_b->list + 8);
        uint64_t n = g_b->count_list ? e : (e >= b ? (e - b) / 8 : 0);
        if (!b || n > 4096) return 0;
        *data = b;
        return (int)n;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}
uintptr_t At(uintptr_t data, int i) {
    __try { return *(uintptr_t*)(data + (uint64_t)i * 8); } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}
bool Pos(uintptr_t m, double* x, double* z) {
    alignas(32) double c[4] = {};
    __try { (*(void* (***)(double*, uintptr_t))m)[g_b->pos_slot](c, m); } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    if (!std::isfinite(c[0]) || !std::isfinite(c[2])) return false;
    *x = c[0]; *z = c[2];
    return true;
}
}  // namespace

void ReadMachines(uintptr_t site) {
    if (!g_checked) {
        g_checked = true;
        for (auto& b : BUILDS) if (!strcmp(ml->game_id, b.id)) g_b = &b;
        ml->Log(MOD, g_b ? "maquinas: lidas direto do jogo" : "maquinas: build desconhecido, fora do mapa");
    }
    static int wait = 0;
    if (!g_b || !site || !g_show_pois || --wait > 0) return;
    wait = 30;                                           // about twice a second
    std::vector<Poi> now;
    uintptr_t data = 0;
    int n = Count(site, &data);
    for (int i = 0; i < n && now.size() < 512; i++) {
        uintptr_t m = At(data, i);
        char name[128];
        double x, z;
        if (!m || !ml->MachineName(m, name, sizeof name) || !name[0] || !Pos(m, &x, &z)) continue;
        now.push_back({ name, x, z });
    }
    std::lock_guard<std::mutex> lk(g_poi_mx);
    g_pois.swap(now);
}
