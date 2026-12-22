// keys.cpp - the tick: the ground, the stakes and the keys (on foot / in a machine).
#include "state.h"

// The loader's key settings only take Alt together with another key, so it is read here.
bool AltHeld() {
    DWORD pid = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &pid);
    return pid == GetCurrentProcessId() && (GetAsyncKeyState(VK_MENU) & 0x8000);
}

void OnTick(uintptr_t site) {
    g_site = site;
    ReadGround(site);
    BuildWorld(site);
    PlantTick(site);
    ReadMachines(site);
    if (ml->KeyPressed(MOD, "show stakes")) {
        g_show_world = !g_show_world;
        ml->Toast(g_show_world ? "Road planner: estacas visiveis" : "Road planner: estacas escondidas");
    }
    if (ml->KeyPressed(MOD, "panel")) { g_open = !g_open; ml->FreeMouse(MOD, 0); }   // the frame frees the mouse while Alt is held
    double p[3];
    struct { const char* key; int what; const char* note; } keys[] = {
        { "set start", 0, "" }, { "set end", 1, "fim marcado" },
        { "add via", 2, "ponto obrigatorio adicionado" }, { "add prefer", 3, "ponto de preferencia adicionado" },
        { "add avoid", 4, "area a evitar adicionada" }, { "remove guide", 5, "sugestao mais proxima removida" },
    };
    for (auto& k : keys) {
        if (!ml->KeyPressed(MOD, k.key) || !ml->PlayerPos(site, p)) continue;
        std::lock_guard<std::mutex> lk(g_mx);
        const char* note = k.note;
        switch (k.what) {
            case 0: note = MarkNext(p[0], p[2]); break;   // the start, then the end
            case 1: SetEnd(p[0], p[2]); break;
            case 2: AddGuide(RP_GUIDE_VIA, p[0], p[2]); break;
            case 3: AddGuide(RP_GUIDE_PREFER, p[0], p[2]); break;
            case 4: AddGuide(RP_GUIDE_AVOID, p[0], p[2]); break;
            case 5: if (!EraseNearest(p[0], p[2], 1e9)) note = "nao ha sugestao para remover"; break;
        }
        char t[96];
        snprintf(t, sizeof t, "Road planner: %s", note);
        ml->Toast(t);
    }
    if (ml->KeyPressed(MOD, "plan")) {
        std::lock_guard<std::mutex> lk(g_mx);
        bool can = g_marks.has_a && g_marks.has_b;
        StartPlan();
        ml->Toast(can ? "Road planner: planejando..." : "Road planner: marque o inicio e o fim primeiro");
    }
}
