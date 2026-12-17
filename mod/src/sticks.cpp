// sticks.cpp - plants the game's own grade sticks ("varas") at the stakes, and takes them out again.
//
// The sticks are real: the machines' grade hold follows them, the other players see them, and the game saves them.
// Nothing is written to the game's memory here: every change goes through the function the game itself calls when
// the player plants or pulls a stick. It checks the edit, and in someone else's session it asks the host.
// Only the group's sticks are read in place. Known for one build; on any other Init says no and the buttons go away.
#include "sticks.h"

#include <cstring>

namespace sticks {
static const char* const BUILD = "25c710534b58";
static const uint32_t F_EDIT = 0x1170A20;       // bool (site, const Edit*): the player's edit
static const uint32_t S_GROUPS = 0x1610;        // Group[8]
static uint8_t* g_base = nullptr;

struct Group { uint8_t road, pad[3]; uint32_t next_id; const Stick *begin, *end, *cap; };
static_assert(sizeof(Stick) == 24 && sizeof(Group) == 32 && sizeof(Edit) == 28, "the game's own layout");

bool Init(const MLApi* ml) {
    g_base = nullptr;
    if (!ml || ml->version < 3 || !ml->game_id || strcmp(ml->game_id, BUILD)) return false;
    static const uint8_t edit[] = { 0x41, 0x57, 0x41, 0x56, 0x41, 0x54, 0x55, 0x57, 0x56, 0x53, 0x48, 0x81, 0xec, 0x50, 0x01, 0x00, 0x00, 0x48, 0x8d, 0x05 };
    __try { if (!memcmp(ml->game + F_EDIT, edit, sizeof edit)) g_base = ml->game; } __except (EXCEPTION_EXECUTE_HANDLER) {}
    return g_base != nullptr;
}
bool Ready() { return g_base != nullptr; }

int Read(uintptr_t site, int group, Stick* out, bool* road) {
    if (!g_base || !site || group < 0 || group >= GROUPS) return -1;
    __try {
        const Group& g = ((const Group*)(site + S_GROUPS))[group];
        ptrdiff_t n = g.end - g.begin;
        if (n < 0 || n > FULL || g.road > 1) return -1;
        if (n) memcpy(out, g.begin, (size_t)n * sizeof(Stick));
        *road = g.road != 0;
        return (int)n;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
}

bool Apply(uintptr_t site, const Edit& e) {
    if (!g_base || !site) return false;
    __try { return ((bool (*)(uintptr_t, const Edit*))(g_base + F_EDIT))(site, &e); }
    __except (EXCEPTION_EXECUTE_HANDLER) { g_base = nullptr; return false; }   // not what was expected: never again
}
}  // namespace sticks
