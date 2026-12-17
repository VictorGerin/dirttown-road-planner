// road_planner.cpp - the Road Planner code mod for the Dirt Town Mod Loader (4.x).
//
// What this DLL does
//   * owns the planner route (core/rp.c) and runs its heavy steps (A*, grade DP) on a worker thread;
//   * reads a coarse overview of the site for the mini map (heights asked through the same Luau queue);
//   * adds Luau functions (table `roadplanner`) so a machine script feeds it terrain heights
//     (terrain.height is only reachable from Luau) and reads stakes and points back for markers;
//   * draws a panel with the game's Dear ImGui: mini map where the player clicks the start, the end
//     and suggestions (must pass / prefer / avoid), the preview coloured by cut and fill, the profile,
//     weight sliders, the seed, and save / load of a project;
//   * keys: the same marks on foot, at the player's position;
//   * reads the ground itself on the game build it knows (game_view.cpp), so no machine is needed to plan;
//   * draws the stakes, the road line and an arrow to the nearest stake over the game's picture.
//
// The parts are listed in state.h. The Luau side is mod/road_planner/scripts/road_planner.luau.
// See docs/arquitetura.md and docs/interface.md.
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
    ml->Log(MOD, ground::Init(ml) ? "terreno: lido direto do jogo, sem carrinho"
                                  : "terreno: versao do jogo desconhecida, precisa do carrinho de topografia");
    ml->Log(MOD, camera::Init(ml) ? "estacas: desenhadas na tela, pela camera do jogo"
                                  : "estacas: versao do jogo desconhecida, ficam so as marcas do script");
    g_sticks_can = sticks::Init(ml);
    ml->Log(MOD, g_sticks_can ? "varas: fincadas pela funcao do proprio jogo"
                              : "varas: versao do jogo desconhecida, sem o botao de fincar");
    if (!ml->Subscribe(MOD, ML_TICK, (void*)&OnTick)) ml->Log(MOD, "sem o evento tick: teclas desligadas");
    if (!ml->Subscribe(MOD, ML_FRAME, (void*)&OnFrame)) ml->Log(MOD, "sem o evento frame: painel desligado");
    AddLuauFunctions();
    std::thread(Worker).detach();
    ml->Log(MOD, "pronto");
    return TRUE;
}
