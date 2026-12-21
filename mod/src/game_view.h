// game_view.h - the two things the loader's C API does not give a code mod: the camera and the ground.
//
// Both are read in place, nothing is written. The ground functions only exist for the game build they were found in
// (game_id) and only when the code there has the bytes expected; on any other build ground::Init says no and the
// mod falls back to the survey cart (terrain.height from Luau).
#pragma once
#include "modloader.h"
#include "view_math.h"

namespace ground {
enum Read { FAIL = 0, GOOD, OUTSIDE, STALE };   // OUTSIDE: off the map, the height is the edge's
bool Init(const MLApi* ml);                     // once; false: unknown build
bool Ready();
// main thread (ML_TICK) only
Read Height(uintptr_t site, double x, double z, double* h);
bool Area(uintptr_t site, double out[4], double* cell);                     // the map: x0, z0, x1, z1 in metres (what is not OUTSIDE); cell: of the ground, metres
double Soil(uintptr_t site, double x, double h, double z);   // cost factor of the ground there (1 = dirt)
}

namespace camera {
bool Init(const MLApi* ml);                     // once; false: unknown build
// the view the game draws with now; false when there is none
bool Get(uintptr_t site, ViewCam* out);
}
