// sticks.h - the game's grade sticks: what is planted, and the player's edits. Main thread (ML_TICK) only.
#pragma once
#include "modloader.h"

namespace sticks {
const int GROUPS = 8, FULL = 256;               // the game's limits: groups (colours), sticks in one
struct Stick { float x, z, mark, base; int steps; uint32_t id; };   // mark: the height to dig or fill to
enum Op : uint8_t { PLANT, PULL, STEPS, MODE, CLEAR };
struct Edit { uint8_t group, op, pad[2]; uint32_t id; uint8_t road, pad2[3]; int steps; float x, z, mark; };

bool Init(const MLApi* ml);                     // once; false: unknown build
bool Ready();
int Read(uintptr_t site, int group, Stick* out, bool* road);   // out: FULL of them; how many, or -1
bool Apply(uintptr_t site, const Edit& e);      // false: the game refused (its log says why)
}
