// panel.cpp - the panel in three steps: mark, adjust, build. The mini map stays on top in all of them.
#include "state.h"
#include "ui.h"

static bool Planning() {
    return g_rt && rp_route_status(g_rt) != RP_DONE && rp_route_status(g_rt) != RP_FAILED;
}

static void PlanButton() {
    if (Planning()) {
        char val[32]; snprintf(val, sizeof val, "%.0f %%", g_progress * 100);
        paper::Gauge("Progresso", g_progress, val, paper::kInk, 52);
    } else if (ui::Wide("Planejar a estrada", g_rev != g_plan_rev && g_marks.has_a && g_marks.has_b)) {
        StartPlan();
        if (g_rt && g_step == S_MARK && g_marks.has_a && g_marks.has_b) g_step = S_ADJUST;
    }
}

static const double ENOUGH = 20;                   // m3: less than this is a few blades of dirt

// what was found, and whether the marks or weights changed since
static void Result() {
    if (!g_snap.done) return;
    ui::Text("Estrada de %.0f m, rampa maxima %.1f %%. Cortar %.0f m3, aterrar %.0f m3.",
             g_snap.length, g_snap.max_grade * 100, g_snap.cut, g_snap.fill);
    if (g_snap.cut_at >= 0 && g_snap.deep_cut >= 0.05) ui::Text("Corte mais fundo: %.2f m, na estaca E%d.", g_snap.deep_cut, g_snap.cut_at);
    if (g_snap.fill_at >= 0 && g_snap.deep_fill >= 0.05) ui::Text("Aterro mais alto: %.2f m, na estaca E%d.", g_snap.deep_fill, g_snap.fill_at);
    if (g_snap.missing <= ENOUGH) ui::Text("Do inicio ao fim, a terra cortada atras da para o aterro da frente.");
    else {
        ui::Text("Faltam %.0f m3 de terra perto da estaca E%d: a que vem de tras nao chega la.", g_snap.missing, g_snap.short_at);
        if (g_rev == g_plan_rev && g_snap.missing_back < 0.5 * g_snap.missing) {
            ui::Text("Comecando pelo outro lado, faltam so %.0f m3.", g_snap.missing_back);
            if (ui::Wide("Comecar pelo outro lado")) { SwapEnds(); StartPlan(); return; }
        }
    }
    if (g_rev != g_plan_rev) paper::Note("Voce mudou algo depois deste calculo: planeje de novo para atualizar.");
}

// ------------------------------------------------------------------ 1: mark
static void StepMark(const double* me) {
    const Marks& m = g_marks;
    ui::Text("Inicio: %s   |   Fim: %s", m.has_a ? "marcado" : "falta marcar", m.has_b ? "marcado" : "falta marcar");
    if (m.has_a && m.has_b) PlanButton();
    else if (ui::Wide(m.has_a ? "Marcar o fim aqui onde estou" : "Marcar o inicio aqui onde estou", true) && me) {
        snprintf(g_status, sizeof g_status, "%s", MarkNext(me[0], me[2]));
        g_tool = g_marks.has_a ? T_END : T_START;
    }

    paper::Sub("Ou escolha e clique no mapa");
    static const char* const tools[] = { "Inicio", "Fim", "Passar", "Preferir", "Evitar", "Apagar" };
    static const char* const hints[] = {
        "Clique no mapa onde a estrada comeca.", "Clique no mapa onde a estrada termina.",
        "A estrada passa por este ponto, na ordem em que voce marcar.", "A estrada tenta passar neste circulo.",
        "A estrada foge deste circulo.", "Apaga a sugestao mais perto do clique (o botao direito tambem apaga).",
    };
    int t = ui::Grid(tools, g_tool);
    if (t >= 0) g_tool = t;
    paper::Note(hints[g_tool]);
    if (g_tool == T_PREFER || g_tool == T_AVOID) {
        ui::Slider("##nr", "Raio (m)", &g_new_r, 10, 300, "%.0f");
        if (g_tool == T_PREFER) ui::Slider("##ns", "Forca da preferencia", &g_new_s, 0.1f, 0.9f, "%.2f");
        else {
            ImGui::Checkbox("Proibido (senao so caro)", &g_new_forbid);
            if (!g_new_forbid) ui::Slider("##ns", "Custo extra", &g_new_s, 0.1f, 0.9f, "%.2f");
        }
    }
    static const char* const edits[] = { "Desfazer", "Limpar sugestoes" };
    int e = ui::Grid(edits);
    if (e == 0) snprintf(g_status, sizeof g_status, "%s", Undo() ? "desfeito" : "nada para desfazer");
    if (e == 1) {
        snprintf(g_status, sizeof g_status, "%s", m.guides.empty() ? "nao ha sugestoes" : "sugestoes apagadas: Desfazer traz de volta");
        ClearGuides();
    }
    paper::Note(g_status);

    static bool map = false;
    if (ui::Fold("Opcoes do mapa", "map", &map)) {
        ui::Slider("##area", "Area do mapa (m)", &g_area, 256, 2048, "%.0f");
        static const char* const b[] = { "Ler em volta de mim", "Centralizar" };
        int k = ui::Grid(b);
        if (k == 0 && me) StartOverview(me[0], me[2], g_area);
        if (k >= 0) { g_zoom = 1; g_panx = g_panz = 0; }
        paper::Note("Roda do mouse: zoom. Botao do meio: arrasta o mapa.");
    }
}

// ------------------------------------------------------------------ 2: adjust
static void StepAdjust() {
    static const char* const presets[] = { "Curta", "Equilibrada", "Menos terra" };
    static const float value[] = { 0.05f, 0.5f, 0.95f };
    int on = -1;
    for (int i = 0; i < 3; i++) if (fabsf(g_balance - value[i]) < 0.005f) on = i;
    int p = ui::Grid(presets, on);
    if (p >= 0 && p != on) { g_balance = value[p]; g_rev++; }

    rp_params& q = g_params;
    auto slide = [](const char* id, const char* label, double* v, double unit, float lo, float hi, const char* fmt) {
        float f = (float)(*v / unit);
        if (!ui::Slider(id, label, &f, lo, hi, fmt)) return false;
        *v = f * unit;
        g_rev++;
        return true;
    };
    slide("##wd", "Largura da estrada (m)", &q.road_width, 1, 3, 20, "%.1f");
    if (slide("##gm", "Rampa maxima %", &q.grade_max, 0.01, 2, 30, "%.1f")) q.grade_ideal = fmin(q.grade_ideal, fmax(q.grade_max - 0.005, 0.01));
    bool limit = q.depth_max > 0;
    if (ImGui::Checkbox("Evitar cortes fundos", &limit)) { q.depth_max = limit ? 0.5 : 0; g_rev++; }
    if (limit) {
        slide("##dm", "Corte ou aterro ate (m)", &q.depth_max, 1, 0.2f, 3, "%.1f");
        paper::Note("So passa disso onde a rampa maxima obriga: ai, aumente a rampa maxima.");
    }
    bool haul = q.w_haul > 0;
    if (ImGui::Checkbox("Cortar primeiro, aterrar depois", &haul)) { q.w_haul = haul ? 1 : 0; g_rev++; }
    paper::Note("A terra que sobra fica no comeco: o trator so empurra para a frente.");
    PlanButton();
    if (ui::Wide("Tentar outro caminho") && !Planning()) { g_seed++; g_seed_random = false; StartPlan(); }
    if (Planning() || !g_snap.done) paper::Note(g_status);
    Result();

    static bool more = false;
    if (!ui::Fold("Avancado", "adv", &more)) return;
    if (ui::Slider("##bal", "Curta  <->  Menos terra", &g_balance, 0, 1, "%.2f")) g_rev++;
    if (slide("##gi", "Rampa ideal %", &q.grade_ideal, 0.01, 1, 20, "%.1f")) q.grade_max = fmax(q.grade_max, q.grade_ideal + 0.005);
    slide("##gr", "Peso da rampa", &q.w_grade, 1, 0, 20, "%.1f");
    slide("##cu", "Suavidade das curvas", &q.w_curve, 1, 0, 10, "%.1f");
    slide("##so", "Evitar rocha / lama", &q.w_soil, 1, 0, 5, "%.1f");
    slide("##cf", "Resolucao final (m)", &q.cell_fine, 1, 1, 16, "%.0f");
    slide("##sp", "Entre estacas (m)", &q.station_spacing, 1, 5, 50, "%.0f");
    ui::Text("Semente (o mesmo numero repete o mesmo caminho)");
    ImGui::SetNextItemWidth(ui::Avail());
    if (ImGui::InputScalar("##seed", ImGuiDataType_U64, &g_seed)) g_rev++;
    ImGui::Checkbox("Nova a cada calculo", &g_seed_random);
    ImGui::Checkbox("Mostrar amostras no mapa", &g_show_samples);
}

// ------------------------------------------------------------------ 3: build
static void StepBuild(const double* me) {
    if (!g_snap.done) {
        ui::Text(Planning() ? "Calculando a estrada..." : "Ainda nao ha estrada planejada.");
        if (Planning() || (g_marks.has_a && g_marks.has_b)) PlanButton();
        else if (ui::Wide("Marcar o inicio e o fim", true)) g_step = S_MARK;
        return;
    }
    std::shared_ptr<const WorldPlan> w = World();
    if (w && w->posts.size() == g_snap.stakes.size() && me) {
        const int n = (int)w->posts.size();
        double d = 0;
        int next = NextStake(*w, me[0], me[2], &d);
        if (next < 0) ui::Text("Estrada pronta: todas as estacas na altura.");
        else {
            double delta = w->posts[(size_t)next].grade - w->posts[(size_t)next].ground;
            ui::Text("Proxima: estaca E%d, a %.0f m de voce.", next, d);
            paper::Font f(paper::fBold, 21);
            ImGui::PushStyleColor(ImGuiCol_Text, DeltaColour(delta));
            ui::Text(fabs(delta) < 0.005 ? "Na altura certa" : delta < 0 ? "Cortar %.2f m" : "Aterrar %.2f m", fabs(delta));
            ImGui::PopStyleColor();
        }
        if (next >= 0) {
            const rp_stake& s = g_snap.stakes[(size_t)next];
            if (s.delta < -ON_GRADE) paper::Note("Corte e empurre a terra para a frente, no sentido do fim.");
            else if (s.delta > ON_GRADE && s.spare > -ENOUGH) paper::Note("A terra deste aterro vem do corte de tras.");
            else if (s.delta > ON_GRADE) paper::Note("A terra de tras nao chega aqui: traga de outro lugar.");
        }
        if (w->live) {
            char val[32]; snprintf(val, sizeof val, "%d de %d", w->done, n);
            paper::Gauge("Prontas", n ? (float)w->done / n : 0, val, IM_COL32(40, 130, 40, 255));
            paper::Note("Uma estaca fica pronta sozinha quando o chao chega a 10 cm da altura dela.");
        } else paper::Note("Esta versao do jogo nao deixa medir o chao: confira a altura pelas estacas.");
    }
    paper::Sub("Perfil: chao marrom, estrada vermelha");
    DrawProfile(ImVec2(ui::Avail(), 120 * paper::S()));
    Result();
    bool show = g_show_world;
    if (ImGui::Checkbox("Mostrar estacas e seta no mundo", &show)) g_show_world = show;
}

static void Project() {
    static bool open = false;
    if (!ui::Fold("Projeto: salvar e carregar", "proj", &open)) return;
    ImGui::SetNextItemWidth(ui::Avail());
    ImGui::InputText("##proj", g_project, sizeof g_project);
    static const char* const b[] = { "Salvar", "Carregar" };
    int k = ui::Grid(b);
    if (k >= 0) { g_io = k + 1; g_cv.notify_all(); }
    paper::Note(g_status);
}

// The camera stays the player's with the panel open; the mouse comes to the panel while Alt is held. A text being
// typed or a slider being dragged keeps it until it ends: Alt+letter types nothing, and a drag must see its release.
static bool g_busy = false;                        // one of the panel's widgets was in use in the last frame

void OnFrame(uintptr_t site) {
    if (!g_open && !g_show_world) return;
    MLImGui g;
    if (!ml->ImGui(&g)) return;
    paper::Begin(g);
    if (g_show_world) DrawWorld(site);
    if (!g_open) { g_busy = false; return; }

    const bool mouse = AltHeld() || g_busy;
    ml->FreeMouse(MOD, mouse ? 1 : 0);
    // with the mouse hidden, a click that digs must not press a button under it, nor the walking keys move in the panel
    const ImGuiWindowFlags input = ImGuiWindowFlags_NoNavInputs | (mouse ? 0 : ImGuiWindowFlags_NoMouseInputs);

    // the window is never larger than the screen nor outside it, whatever was saved from before
    const float S = paper::S(), clip = 26 * S;         // clip: the clipboard's clip stands above the sheet
    const ImVec2 scr = ImGui::GetIO().DisplaySize, most(scr.x, scr.y - clip);
    ImGui::SetNextWindowSizeConstraints(ImVec2(fminf(380 * S, most.x), fminf(420 * S, most.y)), most);
    ImGui::SetNextWindowSize(ImVec2(fminf(540 * S, most.x), fminf(960 * S, most.y)), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowPos(ImVec2(40 * S, 40 * S), ImGuiCond_FirstUseEver);
    if (ImGui::Begin("##road_planner", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | input)) {
        paper::KeepOnScreen();
        paper::Sheet();
        const bool close = paper::Title("ESTRADAS", "Fechar");
        std::lock_guard<std::mutex> lk(g_mx);
        paper::Font font(paper::fLabel, paper::kLabel * 0.95f);
        paper::Note(!mouse ? "Segure Alt para usar o mouse no painel." : AltHeld() ? "Solte Alt para mover a camera."
                                                                                   : "Digitando: Enter termina e solta a camera.");
        static const char* const steps[] = { "1 Marcar", "2 Ajustar", "3 Construir" };
        int s = ui::Grid(steps, g_step);
        if (s >= 0) g_step = s;

        // the rest scrolls when the screen is short; the bar is always there, so the widths never jump
        const float pad = std::floor(7 * S);               // room between the widgets and the bar
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() - pad);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(pad, 0));
        ImGui::BeginChild("##body", ImVec2(0, 0), ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_AlwaysVerticalScrollbar | input);
        ImGui::PopStyleVar();
        double me[3];
        uintptr_t st = g_site.load();
        bool here = st && ml->PlayerPos(st, me) != 0;
        if (!g_ov.active && here) StartOverview(me[0], me[2], g_area);   // first time: read around the player

        float full = ui::Avail(), side = std::floor(fminf(full, fmaxf(ImGui::GetWindowHeight() * 0.5f, 220 * S)));
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::floor((full - side) * 0.5f));
        DrawMiniMap(side, g_step == S_MARK);
        if (g_ov.active && g_ov.pending > 0)
            ui::Text("Lendo o relevo: %d %%", (int)(100 - 100.0 * g_ov.pending / (Overview::N * Overview::N)));

        if (g_step == S_MARK) StepMark(here ? me : nullptr);
        else if (g_step == S_ADJUST) StepAdjust();
        else StepBuild(here ? me : nullptr);
        Project();
        ImGui::EndChild();
        g_busy = ImGui::IsAnyItemActive() && ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
        if (close) { g_open = g_busy = false; ml->FreeMouse(MOD, 0); }
    } else g_busy = false;
    ImGui::End();
}
