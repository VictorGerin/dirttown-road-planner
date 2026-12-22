// state.h - what the parts of the mod share: the marks, the plan, the mini map's heights, the stakes to draw.
//
//   planning.cpp   marks (with undo), the planner, the worker thread
//   projects.cpp   save / load
//   ground_feed.cpp  heights read by the DLL itself
//   stakes.cpp     the stakes, the road line and the arrow in the world; how much work is done
//   planting.cpp   the game's own grade sticks at the stakes (sticks.cpp talks to the game)
//   minimap.cpp    the mini map and the profile
//   panel.cpp      the panel in three steps (ui.h: widgets that never leave it)
//   keys.cpp       the keys and the tick
//   machines.cpp   the site's machines for the mini map, read in place
//   road_planner.cpp  DllMain
#pragma once
#include "paper.h"   // modloader.h + Dear ImGui (the game's 1.92.9 docking build)

extern "C" {
#include "rp.h"
}

#include <atomic>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

inline const char* const MOD = "road_planner";
inline const MLApi* ml = nullptr;
inline HMODULE g_self = nullptr;

// ------------------------------------------------------------------ state (all under g_mx)
struct Level { bool fixed = false; double h = 0; };   // the road's height at a mark: the ground's, or this one (absolute)
struct Guide { int kind; double x, z, r, s; Level lv; };   // rp_guide kinds: 0 via, 1 prefer, 2 avoid

struct Marks {                          // everything the player marked: one step of "undo"
    bool has_a = false, has_b = false;
    rp_vec2 a{}, b{};
    Level la, lb;
    std::vector<Guide> guides;
};

struct Snapshot {                       // the last result, for the panel
    std::vector<rp_vec2> path;
    std::vector<rp_stake> stakes;
    std::vector<float> samples;         // x, z, level (thinned)
    std::vector<rp_ground> ground;      // the ground read between the stakes
    double length = 0, cut = 0, fill = 0, max_grade = 0;
    double radius = 0;                      // the tightest curve of the centre line, m (0 = straight)
    double edge = 1e9;                      // metres from the side of the road to the map's edge, the least
    double side = 0;                        // m3 of cut + fill only to make it flat across
    double missing = 0, missing_back = 0;   // m3 a bulldozer lacks on the way, from the start and from the end
    double deep_cut = 0, deep_fill = 0;     // metres, the deepest planned
    int cut_at = -1, fill_at = -1;          // and at which stake
    double off_mark = 0;                    // metres the road misses a mark's height by, the max grade being in the way
    int off_at = -1;
    int short_at = -1;                      // the stake where it lacks the most
    int total_samples = 0, reexpansions = 0;
    uint64_t seed = 0;
    bool done = false;
};

struct Overview {                       // height grid of the whole map, for the mini map
    static const int kMaxCells = 1 << 22; // 4M points (16 MB of heights)
    int nx = 0, nz = 0;                 // points across and down
    double x0 = 0, z0 = 0, c = 4;       // first point's corner, point size (metres)
    double cx = 0, cz = 0, size = 1024; // centre and the longer side, metres
    std::vector<float> h;               // nx*nz
    std::vector<unsigned char> have;    // 1 read, 2 off the map
    int pending = 0, total = 0;
    int step = 1, rr = 0;               // reading pass: every step-th point, coarse to fine; rr: cursor in it
    bool active = false, whole = false; // whole: the game's map bounds, not a square around the player
    float lo = 0, hi = 1;
    double cell() const { return c; }
    double x_of(int i) const { return x0 + (i + 0.5) * c; }
    double z_of(int j) const { return z0 + (j + 0.5) * c; }
    // the next point to read, coarse to fine (a 64-point lattice first, then halving); -1 when none is left
    int Next() {
        while (pending > 0 && step >= 1) {
            int sx = (nx + step - 1) / step, sz = (nz + step - 1) / step;
            while (rr < sx * sz) {
                int k = rr++;
                int i = (k % sx) * step, j = (k / sx) * step;
                int q = j * nx + i;
                if (!have[q]) return q;
            }
            if (step == 1) { rr = 0; return -1; }   // only points that waited are left: start over
            step /= 2; rr = 0;
        }
        return -1;
    }
    // the best known height at (i, j): itself, else the nearest coarser lattice point read
    bool At(int i, int j, float* out) const {
        for (int s = 1; s <= 64; s *= 2) {
            int q = (j / s * s) * nx + i / s * s;
            if (have[q] == 1) { *out = h[q]; return true; }
            if (have[q] == 2) return false;
        }
        return false;
    }
    void Put(int q, float v) { h[q] = v; have[q] = 1; pending--; lo = fminf(lo, v); hi = fmaxf(hi, v); }
};

inline std::mutex g_mx;
inline std::condition_variable g_cv;
inline rp_route* g_rt = nullptr;
inline rp_params g_params;
inline bool g_has_land = false;             // where the map ends: x0, z0, x1, z1 (known when the DLL reads the ground)
inline double g_land[4] = {};
inline double g_land_cell = 0.25;            // metres between the heights the game keeps: between them there is nothing more to read
inline float g_balance = 0.5f;
inline Marks g_marks;
inline std::vector<Marks> g_undo;
inline int g_rev = 0, g_plan_rev = 0;    // marks and weights: differ when the plan shown is older than them
inline uint64_t g_seed = 1;
inline bool g_seed_random = false;
inline Snapshot g_snap;
struct Brief { bool has = false; double length = 0, cut = 0, fill = 0, max_grade = 0, deep_cut = 0; };
inline Brief g_before;                  // the plan before this one: what did the last change do?
inline bool g_auto = true;              // plan again by itself after a change in step 2
inline Overview g_ov;
// heights already read this session (0.5 m grid): a new map or route takes them from here, not from the game
struct HCell { float h, soil; };
inline std::unordered_map<uint64_t, HCell> g_hcache;
inline uint64_t HKey(double x, double z) {
    return ((uint64_t)(uint32_t)(int32_t)floor(x * 2.0) << 32) | (uint32_t)(int32_t)floor(z * 2.0);
}
inline char g_status[200] = "marque o inicio e o fim (no mapa ou a pe)";
inline float g_progress = 0;
inline std::atomic<bool> g_quit{false};
inline std::atomic<bool> g_open{false};
inline std::atomic<uintptr_t> g_site{0};
inline char g_project[48] = "projeto";
inline int g_io = 0;                    // 1 save, 2 load: done by the worker

// ------------------------------------------------------------------ the panel
enum Step { S_MARK, S_ADJUST, S_BUILD };
enum Tool { T_START, T_END, T_VIA, T_PREFER, T_AVOID, T_ERASE };
inline int g_step = S_MARK;
inline int g_tool = T_START;
inline float g_new_r = 40, g_new_s = 0.6f;         // radius and strength of a new prefer / avoid circle
inline bool g_new_forbid = true;
inline float g_zoom = 1, g_panx = 0, g_panz = 0;   // view of the mini map
inline float g_area = 1024;
inline bool g_show_samples = false;

// the site's machines for the mini map, from the cart's script (world.machines); own lock, the script runs often
struct Poi { std::string name; double x, z; };
inline std::mutex g_poi_mx;
inline std::vector<Poi> g_pois;          // shown (g_poi_mx)
inline bool g_show_pois = true;

// ------------------------------------------------------------------ the world
// built by the tick, read by the frame, so drawing never waits for the planner
struct WorldPlan {
    struct Post { double x, z, ground, grade, nx, nz; bool done; };   // nx, nz: across the road, unit
    struct Flag { int kind; double x, z, ground, r, grade; bool read; };   // kind: -2 start, -1 end, else the guide's
    std::vector<Post> posts;
    std::vector<Flag> flags;
    double half = 3;                    // half the road's width
    int done = 0;                       // posts at the grade's height
    bool live = false;                  // the ground was read now: only then is "done" known
};
inline std::mutex g_world_mx;
inline std::shared_ptr<const WorldPlan> g_world;
inline std::atomic<bool> g_show_world{true};
inline std::atomic<ULONGLONG> g_world_drawn{0};   // when the camera was last found
inline const double ON_GRADE = 0.10;              // metres: this close to the grade, a stake is done

// the game's grade sticks: the panel asks, the tick does it
inline std::atomic<bool> g_sticks_can{false};     // this build's sticks are known
inline std::atomic<int> g_sticks_ask{0};          // 1 plant one at every stake, 2 take ours out
inline char g_sticks_note[200] = "";              // under g_mx, as the next two: the road they were planted for
inline double g_sticks_length = 0, g_sticks_cut = 0;

// ------------------------------------------------------------------ the parts
// planning.cpp (g_mx held)
void StartPlan();
void StartOverview(double cx, double cz, double size);   // a square around a point (no map bounds known)
bool StartWholeMap(uintptr_t site);                      // the whole map from the game's bounds; false: unknown
void PushUndo();                                  // before every change of the marks
bool Undo();
const char* MarkNext(double x, double z);         // the start, then the end; returns what it did
void SetStart(double x, double z);
void SetEnd(double x, double z);
void AddGuide(int kind, double x, double z);
bool EraseNearest(double x, double z, double maxd);
void ClearGuides();
void SwapEnds();                                  // the same road built from its other end
void Worker();                                    // the thread; takes g_mx itself
// projects.cpp (g_mx held)
void SaveProject();
void LoadProject();
void DefaultSettings();                           // the weights and measures, not the marks
void SaveSettings();                              // kept from one game to the next
void LoadSettings();
// ground_feed.cpp
void ReadGround(uintptr_t site);
// stakes.cpp
ImU32 DeltaColour(double d);
void DeltaText(double d, char* t, size_t n);
std::shared_ptr<const WorldPlan> World();
int NextStake(const WorldPlan& w, double x, double z, double* dist);   // the nearest not done; -1 when none is left
void BuildWorld(uintptr_t site);
void DrawWorld(uintptr_t site);
// planting.cpp
void PlantTick(uintptr_t site);
// minimap.cpp (g_mx held)
void DrawMiniMap(float side, bool edit);
void DrawProfile(ImVec2 size);
// panel.cpp, keys.cpp, machines.cpp
void OnFrame(uintptr_t site);
void OnTick(uintptr_t site);
bool AltHeld();                                   // Alt is down and the game is in front: the mouse is the panel's
void ReadMachines(uintptr_t site);             // main thread (ML_TICK)
