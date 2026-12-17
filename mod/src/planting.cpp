// planting.cpp - the two buttons of step 3: one grade stick at every stake, and ours out again.
//
// The player's own sticks are never touched: ours go to a group (colour) that is empty or only has ours, and only
// sticks standing where we planted one, or exactly on a stake of this road, are taken out.
#include "state.h"
#include "sticks.h"

#include <algorithm>
#include <deque>

static const char* const COLOUR[sticks::GROUPS] = { "vermelho (Red)", "azul (Blue)", "amarelo (Yellow)", "verde (Green)",
                                                    "preto (Black)", "roxo (Purple)", "rosa (Pink)", "ciano (Cyan)" };
static const int PER_TICK = 4;                     // the game works the group's line out again after each one

struct Spot { float x, z, mark; };
static std::vector<Spot> g_ours;                   // where we planted, this session
static std::deque<sticks::Edit> g_edits;
static int g_refused = 0, g_planted = 0, g_left_out = 0, g_group = -1;
static bool g_pulling = false;

static void Say(const char* fmt, ...) {
    char t[200];
    va_list a; va_start(a, fmt); vsnprintf(t, sizeof t, fmt, a); va_end(a);
    std::lock_guard<std::mutex> lk(g_mx);
    snprintf(g_sticks_note, sizeof g_sticks_note, "%s", t);
}

static bool At(const std::vector<Spot>& v, const sticks::Stick& s) {
    return std::any_of(v.begin(), v.end(), [&](const Spot& p) { return fabsf(p.x - s.x) < 0.02f && fabsf(p.z - s.z) < 0.02f; });
}

static void Begin(uintptr_t site, int ask) {
    std::vector<Spot> road;
    {
        std::lock_guard<std::mutex> lk(g_mx);
        if (g_snap.done) for (const rp_stake& s : g_snap.stakes) road.push_back({ (float)s.x, (float)s.z, (float)s.grade });
        g_sticks_length = ask == 1 ? g_snap.length : 0; g_sticks_cut = g_snap.cut;
    }
    if (ask == 1 && road.empty()) { Say("Planeje a estrada primeiro."); return; }
    std::vector<Spot> mine = g_ours;
    mine.insert(mine.end(), road.begin(), road.end());
    g_edits.clear();
    g_refused = g_planted = g_left_out = 0;
    g_pulling = ask == 2;
    int free_group = -1; bool free_road = false;
    for (int k = 0; k < sticks::GROUPS; k++) {
        static sticks::Stick in[sticks::FULL];
        bool is_road = false, all = true;
        int n = sticks::Read(site, k, in, &is_road);
        if (n < 0) { g_edits.clear(); Say("Nao consegui ler as varas do jogo. Nada foi mudado."); return; }
        for (int i = 0; i < n; i++) {
            if (!At(mine, in[i])) { all = false; continue; }
            sticks::Edit e{}; e.group = (uint8_t)k; e.op = sticks::PULL; e.id = in[i].id;
            g_edits.push_back(e);
        }
        if (all && (free_group < 0 || k == g_group)) { free_group = k; free_road = is_road; }
    }
    if (ask == 2) { if (g_edits.empty()) Say("Nao ha varas do mod para tirar."); return; }
    if (free_group < 0) { g_edits.clear(); Say("As 8 cores ja tem varas suas. Esvazie uma cor no jogo e tente de novo."); return; }
    g_group = free_group;
    if (!free_road) { sticks::Edit e{}; e.group = (uint8_t)g_group; e.op = sticks::MODE; e.road = 1; g_edits.push_back(e); }
    for (size_t i = 0; i < road.size(); i++) {
        if (i >= (size_t)sticks::FULL) { g_left_out++; continue; }
        sticks::Edit e{}; e.group = (uint8_t)g_group; e.op = sticks::PLANT; e.road = 1;
        e.x = road[i].x; e.z = road[i].z; e.mark = road[i].mark;
        g_edits.push_back(e);
    }
}

void PlantTick(uintptr_t site) {
    static uintptr_t of_site = 0;
    if (!sticks::Ready()) { g_sticks_can = false; return; }
    if (site != of_site) { of_site = site; g_ours.clear(); g_edits.clear(); g_group = -1; g_sticks_ask = 0; Say(""); }
    if (g_edits.empty()) {
        int ask = g_sticks_ask.exchange(0);
        if (ask) Begin(site, ask);
        if (g_edits.empty()) return;
    }
    for (int i = 0; i < PER_TICK && !g_edits.empty(); i++) {
        sticks::Edit e = g_edits.front(); g_edits.pop_front();
        bool done = sticks::Apply(site, e);
        if (e.op == sticks::PLANT && done) { g_planted++; g_ours.push_back({ e.x, e.z, e.mark }); }
        else if (!done && e.op != sticks::MODE) g_refused++;
    }
    if (!g_edits.empty()) return;
    if (g_pulling) {
        if (!g_refused) g_ours.clear();
        Say(g_refused ? "O jogo nao deixou tirar %d varas." : "Varas do mod retiradas. As suas ficaram.", g_refused);
    } else if (!g_planted) Say("O jogo recusou as varas. Ha outras varas no mesmo lugar?");
    else if (g_left_out) Say("%d varas no grupo %s. Faltaram %d: cada cor aceita 256. Aumente a distancia entre estacas.", g_planted, COLOUR[g_group], g_left_out);
    else if (g_refused) Say("%d varas no grupo %s. O jogo recusou %d, perto demais de outra vara.", g_planted, COLOUR[g_group], g_refused);
    else Say("%d varas fincadas, grupo %s.", g_planted, COLOUR[g_group]);
    char t[240];
    { std::lock_guard<std::mutex> lk(g_mx); snprintf(t, sizeof t, "Road planner: %s", g_sticks_note); }
    ml->Toast(t);
    ml->Log(MOD, "%s", t);
}
