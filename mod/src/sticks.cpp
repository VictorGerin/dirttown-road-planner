// sticks.cpp - plants the game's own grade sticks ("varas") at the stakes, and takes them out again.
//
// The sticks are real: the machines' grade hold follows them, the other players see them, and the game saves them.
// Nothing is written to the game's memory here: every change goes through the function the game itself calls when
// the player plants or pulls a stick. It checks the edit, and in someone else's session it asks the host.
// Only the group's sticks are read in place. Known for some builds; on any other Init says no and the buttons go away.
#include "sticks.h"

#include <cstring>

namespace sticks {
struct Build {
    const char* id;
    uint32_t edit;                              // bool (site, const Edit*): the player's edit
    uint32_t groups;                            // site + this: Group[8]
    bool count_list;                            // a group's list is {data, count, capacity}, not {begin, end, capacity}
    const uint8_t* bytes; size_t n;             // the edit function's first bytes
};
static const uint8_t k25c7[] = { 0x41, 0x57, 0x41, 0x56, 0x41, 0x54, 0x55, 0x57, 0x56, 0x53, 0x48, 0x81, 0xec, 0x50, 0x01, 0x00, 0x00, 0x48, 0x8d, 0x05 };
static const uint8_t k8bc7[] = { 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x55, 0x57, 0x56, 0x53, 0x48, 0x81, 0xec, 0xc8, 0x00, 0x00, 0x00,
                                 0xc5, 0xf8, 0x11, 0xb4, 0x24, 0x90, 0x00, 0x00, 0x00 };
static const Build BUILDS[] = {
    { "25c710534b58", 0x1170A20, 0x1610, false, k25c7, sizeof k25c7 },
    { "8bc760ee0dcf", 0x11C4FD0, 0x1650, true, k8bc7, sizeof k8bc7 },
};
static const Build* g_b = nullptr;
static uint8_t* g_base = nullptr;

struct Group { uint8_t road, pad[3]; uint32_t next_id; const Stick* data; uint64_t end_or_count, cap; };
static_assert(sizeof(Stick) == 24 && sizeof(Group) == 32 && sizeof(Edit) == 28, "the game's own layout");

bool Init(const MLApi* ml) {
    g_base = nullptr; g_b = nullptr;
    if (!ml || ml->version < 3 || !ml->game_id) return false;
    for (auto& b : BUILDS) {
        if (strcmp(ml->game_id, b.id)) continue;
        __try { if (!memcmp(ml->game + b.edit, b.bytes, b.n)) { g_base = ml->game; g_b = &b; } } __except (EXCEPTION_EXECUTE_HANDLER) {}
    }
    return g_base != nullptr;
}
bool Ready() { return g_base != nullptr; }

int Read(uintptr_t site, int group, Stick* out, bool* road) {
    if (!g_base || !site || group < 0 || group >= GROUPS) return -1;
    __try {
        const Group& g = ((const Group*)(site + g_b->groups))[group];
        int64_t n = g_b->count_list ? (int64_t)g.end_or_count
                                    : (int64_t)(((const Stick*)g.end_or_count) - g.data);
        if (n < 0 || n > FULL || g.road > 1 || (n && !g.data)) return -1;
        if (n) memcpy(out, g.data, (size_t)n * sizeof(Stick));
        *road = g.road != 0;
        return (int)n;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
}

bool Apply(uintptr_t site, const Edit& e) {
    if (!g_base || !site) return false;
    __try { return ((bool (*)(uintptr_t, const Edit*))(g_base + g_b->edit))(site, &e); }
    __except (EXCEPTION_EXECUTE_HANDLER) { g_base = nullptr; return false; }   // not what was expected: never again
}
}  // namespace sticks
