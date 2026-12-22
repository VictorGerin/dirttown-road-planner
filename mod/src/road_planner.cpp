// road_planner.cpp - the Road Planner code mod for the Dirt Town Mod Loader (4.x).
//
// What this DLL does, by itself (no script, no machine):
//   * owns the planner route (core/rp.c) and runs its heavy steps (A*, grade DP) on a worker thread;
//   * reads the ground in place on the game builds it knows (game_view.cpp): the whole map for the mini map,
//     and the heights the route asks for;
//   * reads the site's machines in place for the mini map (machines.cpp);
//   * draws a panel with the game's Dear ImGui: mini map where the player clicks the start, the end
//     and suggestions (must pass / prefer / avoid), the preview coloured by cut and fill, the profile,
//     weight sliders, the seed, and save / load of a project;
//   * keys: the same marks on foot, at the player's position;
//   * draws the stakes, the road line and an arrow to the nearest stake over the game's picture,
//     and plants the game's own grade sticks.
//
// The parts are listed in state.h. See docs/arquitetura.md and docs/interface.md.
#include "state.h"
#include "game_view.h"
#include "sticks.h"

#include <thread>

BOOL WINAPI DllMain(HINSTANCE h, DWORD why, LPVOID) {
    if (why == DLL_PROCESS_DETACH) { g_quit = true; return TRUE; }
    if (why != DLL_PROCESS_ATTACH) return TRUE;
    g_self = h;
    DisableThreadLibraryCalls(h);
    if (!(ml = MLBind())) return TRUE;
    LoadSettings();
    ml->Log(MOD, ground::Init(ml) ? "terreno: lido direto do jogo"
                                  : "terreno: versao do jogo desconhecida, o planejador fica sem terreno");
    ml->Log(MOD, camera::Init(ml) ? "estacas: desenhadas na tela, pela camera do jogo"
                                  : "estacas: versao do jogo desconhecida, sem estacas na tela");
    g_sticks_can = sticks::Init(ml);
    ml->Log(MOD, g_sticks_can ? "varas: fincadas pela funcao do proprio jogo"
                              : "varas: versao do jogo desconhecida, sem o botao de fincar");
    if (!ml->Subscribe(MOD, ML_TICK, (void*)&OnTick)) ml->Log(MOD, "sem o evento tick: teclas desligadas");
    if (!ml->Subscribe(MOD, ML_FRAME, (void*)&OnFrame)) ml->Log(MOD, "sem o evento frame: painel desligado");
    std::thread(Worker).detach();
    ml->Log(MOD, "pronto");
    return TRUE;
}
