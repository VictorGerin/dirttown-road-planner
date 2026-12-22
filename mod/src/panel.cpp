// panel.cpp - the panel in three steps: mark, adjust, build. The mini map stays on top in all of them.
#include "state.h"
#include "ui.h"

#include <algorithm>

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

template <class... A> static const char* Format(const char* fmt, A... a) {
    static char t[256];
    snprintf(t, sizeof t, fmt, a...);
    return t;
}

static const double ENOUGH = 20;                   // m3: less than this is a few blades of dirt

// what was found, and whether the marks or weights changed since
static void Result() {
    if (!g_snap.done) return;
    ui::Text("Estrada de %.0f m, subida de ate %.1f %%. Cortar %.0f m3, aterrar %.0f m3.",
             g_snap.length, g_snap.max_grade * 100, g_snap.cut, g_snap.fill);
    if (g_snap.radius > 0) ui::Text("Curva mais fechada: raio de %.0f m%s.", g_snap.radius,
                                    g_params.min_radius > 0 && g_snap.radius < g_params.min_radius - 0.5 ? " (abaixo do minimo pedido)" : "");
    else ui::Text("Sem curvas: a estrada e reta.");
    if (g_snap.edge < 0) ui::Text("Atencao: parte da pista fica fora do mapa, perto de uma marca. Afaste a marca da borda.");
    else if (g_snap.edge < g_params.edge_margin - 0.1) ui::Text("A pista chega a %.1f m da borda do mapa, por causa de uma marca.", g_snap.edge);
    if (g_snap.side >= 1) ui::Text("Desse volume, %.0f m3 sao para nivelar a pista de lado a lado.", g_snap.side);
    if (g_snap.cut_at >= 0 && g_snap.deep_cut >= 0.05) ui::Text("Corte mais fundo: %.2f m, perto da estaca E%d.", g_snap.deep_cut, g_snap.cut_at);
    if (g_snap.fill_at >= 0 && g_snap.deep_fill >= 0.05) ui::Text("Aterro mais alto: %.2f m, perto da estaca E%d.", g_snap.deep_fill, g_snap.fill_at);
    if (g_snap.missing <= ENOUGH) ui::Text("Do inicio ao fim, a terra cortada atras da para o aterro da frente.");
    else {
        ui::Text("Faltam %.0f m3 de terra perto da estaca E%d: a que vem de tras nao chega la.", g_snap.missing, g_snap.short_at);
        if (g_rev == g_plan_rev && g_snap.missing_back < 0.5 * g_snap.missing) {
            ui::Text("Comecando pelo outro lado, faltam so %.0f m3.", g_snap.missing_back);
            if (ui::Wide("Comecar pelo outro lado")) { SwapEnds(); StartPlan(); return; }
        }
    }
    if (g_snap.off_mark >= g_params.fix_tol + 0.05)
        ui::Text("Nenhum caminho chega na altura pedida: na estaca E%d a estrada fica a %.1f m dela. Aumente a subida maxima, a folga ou mude a altura.", g_snap.off_at, g_snap.off_mark);
    if (g_before.has)
        paper::Note(Format("Antes: %.0f m, subida %.1f %%, cortar %.0f m3, aterrar %.0f m3, corte de ate %.2f m.", g_before.length,
                           g_before.max_grade * 100, g_before.cut, g_before.fill, g_before.deep_cut));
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
        if (!g_ov.whole) ui::Slider("##area", "Area do mapa (m)", &g_area, 256, 2048, "%.0f");
        else ui::Text("Mapa inteiro: %.0f x %.0f m, ponto de %.2f m", g_ov.nx * g_ov.c, g_ov.nz * g_ov.c, g_ov.c);
        ImGui::Checkbox("Mostrar as maquinas no mapa", &g_show_pois);
        static const char* const b[] = { "Ler o mapa de novo", "Centralizar" };
        int k = ui::Grid(b);
        if (k == 0 && !StartWholeMap(g_site.load()) && me) StartOverview(me[0], me[2], g_area);
        if (k >= 0) { g_zoom = 1; g_panx = g_panz = 0; }
        paper::Note("Roda do mouse: zoom. Botao do meio: arrasta o mapa.");
    }
}

// ------------------------------------------------------------------ 2: adjust
static bool Near(double a, double b) { return fabs(a - b) < 0.005; }

// a few named values for one number; none is lit when the number is another one (an old project)
template <int N> static bool Choice(const char* title, const char* const (&names)[N], const double (&values)[N], double* v) {
    paper::Sub(title);
    int on = -1;
    for (int i = 0; i < N; i++) if (Near(*v, values[i])) on = i;
    ImGui::PushID(title);
    int hit = ui::Grid(names, on);
    ImGui::PopID();
    if (hit < 0 || hit == on) return false;
    *v = values[hit];
    g_rev++;
    return true;
}

static bool Measure(const char* id, const char* label, double* v, double unit, float lo, float hi, const char* fmt) {
    float f = (float)(*v / unit);
    if (!ui::Slider(id, label, &f, lo, hi, fmt)) return false;
    *v = f * unit;
    g_rev++;
    return true;
}

// the road's height at one mark, shown from the ground as it is now and kept as an absolute height: digging there
// does not move it
static void MarkHeight(const char* name, int id, const WorldPlan::Flag* f, Level* lv) {
    static int dragged = -1;                       // one step of undo for a whole drag
    if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) dragged = -1;
    if (!f || !f->read) return;
    float up = lv->fixed ? (float)(lv->h - f->ground) : 0;
    ImGui::PushID(id);
    if (ui::Slider("##up", name, &up, -5, 5, "%+.1f")) {
        if (dragged != id) { PushUndo(); dragged = id; }
        up = roundf(up * 10) / 10;
        lv->fixed = fabsf(up) >= 0.05f;            // 0: whatever the ground is
        lv->h = lv->fixed ? f->ground + up : 0;
        g_rev++;
    }
    ImGui::PopID();
}

static void Heights() {
    std::shared_ptr<const WorldPlan> w = World();
    auto flag = [&](int kind, double x, double z) -> const WorldPlan::Flag* {
        if (w) for (auto& f : w->flags) if (f.kind == kind && f.x == x && f.z == z) return &f;
        return nullptr;                            // just marked: the tick has not read its ground yet
    };
    Marks& m = g_marks;
    if (!w || w->flags.empty() || !w->flags[0].read) return;
    paper::Sub("Altura da estrada em cada marca (m)");
    if (m.has_a) MarkHeight("Inicio", 0, flag(-2, m.a.x, m.a.z), &m.la);
    int vias = 0;
    for (Guide& g : m.guides) if (g.kind == RP_GUIDE_VIA) {
        char name[16]; snprintf(name, sizeof name, "Passar P%d", ++vias);
        MarkHeight(name, vias, flag(RP_GUIDE_VIA, g.x, g.z), &g.lv);
    }
    if (m.has_b) MarkHeight("Fim", 1000, flag(-1, m.b.x, m.b.z), &m.lb);
    paper::Note("0 = no chao. Mais = aterrar ate la. Menos = cortar ate la.");
}

static void StepAdjust() {
    rp_params& q = g_params;

    // the result in one line beside the map: the sliders below do not move when it changes
    if (Planning()) ui::Text("Calculando: %.0f %%", g_progress * 100);
    else if (g_snap.done) ui::Text("%.0f m  |  cortar %.0f m3  |  aterrar %.0f m3", g_snap.length, g_snap.cut, g_snap.fill);
    else ui::Text("Ainda sem estrada planejada.");

    paper::Sub("Para que serve a estrada");
    static const char* const uses[] = { "Trilha", "Comum", "Caminhao pesado" };
    static const struct { double width, grade, depth; } use[] = { { 4, 0.18, 0.5 }, { 6, 0.12, 0.5 }, { 8, 0.08, 1 } };
    int on = -1;
    for (int i = 0; i < 3; i++) if (Near(q.road_width, use[i].width) && fabs(q.grade_max - use[i].grade) < 5e-4 && Near(q.depth_max, use[i].depth)) on = i;
    int u = ui::Grid(uses, on);
    if (u >= 0 && u != on) {
        q.road_width = use[u].width; q.grade_max = use[u].grade; q.grade_ideal = 0.75 * q.grade_max; q.depth_max = use[u].depth;
        g_rev++;
    }
    Measure("##wd", "Largura (m)", &q.road_width, 1, 3, 20, "%.1f");
    double was = q.grade_max;
    if (Measure("##gm", "Subida maxima (%)", &q.grade_max, 0.01, 2, 30, "%.1f")) q.grade_ideal *= q.grade_max / was;
    paper::Note(Format("%.0f %% sobe %.1f m a cada 10 m. Menos subida pede mais terra ou mais volta.", q.grade_max * 100, q.grade_max * 10));
    Measure("##em", "Distancia da borda do mapa (m)", &q.edge_margin, 1, 0, 50, "%.0f");
    paper::Note("Contada do lado da pista: a largura inteira fica dentro do mapa.");
    bool limit = q.depth_max > 0;
    if (ImGui::Checkbox("Evitar cortes fundos", &limit)) { q.depth_max = limit ? 0.5 : 0; g_rev++; }
    if (limit) {
        Measure("##dm", "Corte ou aterro ate (m)", &q.depth_max, 1, 0.2f, 3, "%.1f");
        paper::Note("So passa disso onde a subida maxima ou a altura de uma marca obriga.");
    }

    Heights();
    Measure("##ft", "Folga na altura do inicio e do fim (m)", &q.fix_tol, 1, 0.02f, 1, "%.2f");
    paper::Note("A estrada chega a essa distancia da altura marcada, ou busca outro caminho.");

    static const char* const goals[] = { "Curta", "Equilibrada", "Menos terra" };
    static const double goal[] = { 0.05, 0.5, 0.95 };
    double balance = g_balance;
    if (Choice("O que importa mais", goals, goal, &balance)) g_balance = (float)balance;
    static const char* const bends[] = { "Livres", "Normais", "Suaves" };
    static const double bend[] = { 0.5, 1.5, 4 };
    Choice("Curvas (suaves pedem mais terra)", bends, bend, &q.w_curve);
    Measure("##mr", "Raio minimo de curva (m)", &q.min_radius, 1, 0, 200, "%.0f");
    static const char* const rocks[] = { "Tanto faz", "Evitar", "Fugir" };
    static const double rock[] = { 0, 0.5, 2 };
    Choice("Rocha e lama", rocks, rock, &q.w_soil);
    bool haul = q.w_haul > 0;
    if (ImGui::Checkbox("Cortar primeiro, aterrar depois", &haul)) { q.w_haul = haul ? 1 : 0; g_rev++; }
    paper::Note("A terra que sobra fica no comeco: o trator so empurra para a frente.");

    // a change here plans again by itself once there is a road, when the mouse lets go
    ImGui::Checkbox("Recalcular sozinho ao mudar", &g_auto);
    if (g_auto && g_rev != g_plan_rev && (g_snap.done || Planning()) && g_marks.has_a && g_marks.has_b && !ImGui::IsAnyItemActive()) StartPlan();
    PlanButton();
    static const char* const more_[] = { "Tentar outro caminho", "Voltar ao padrao" };
    int k = ui::Grid(more_);
    if (k == 0 && !Planning()) { g_seed++; g_seed_random = false; StartPlan(); }
    if (k == 1) { DefaultSettings(); g_rev++; }
    if (Planning() || !g_snap.done) paper::Note(g_status);
    Result();

    static bool more = false;
    if (!ui::Fold("Avancado", "adv", &more)) return;
    static const char* const fine[] = { "Rapido", "Normal", "Detalhado" };
    static const double cell[] = { 8, 4, 2 };
    Choice("Calculo", fine, cell, &q.cell_fine);
    Measure("##sp", "Distancia entre estacas (m)", &q.station_spacing, 1, 5, 50, "%.0f");
    if (ui::Slider("##bal", "Curta  <->  Menos terra", &g_balance, 0, 1, "%.2f")) g_rev++;
    float from = (float)(100 * q.grade_ideal / q.grade_max);
    if (ui::Slider("##gi", "Subida sem custo (% da maxima)", &from, 10, 100, "%.0f")) { q.grade_ideal = q.grade_max * from / 100; g_rev++; }
    Measure("##gr", "Quanto evitar subidas fortes", &q.w_grade, 1, 0, 20, "%.1f");
    Measure("##pn", "Pontos medidos em volta de cada lugar", &q.patch_points, 1, 0, 128, "%.0f");
    if (q.patch_points >= 1) {
        paper::Note("Mostram se o chao ja e plano, como numa estrada pronta. Mais pontos: mais preciso e mais lento.");
        static const char* const reach[] = { "Borda da estrada", "Proximo ponto" };
        static const double far_[] = { 0, 1 };
        Choice("Ate onde medir", reach, far_, &q.patch_reach);
        Measure("##ps", "Espalhamento (% do limite)", &q.patch_spread, 0.01, 10, 200, "%.0f");
        Measure("##st", "Lugares testados por celula", &q.spot_tries, 1, 1, 16, "%.0f");
    } else paper::Note("0: so a altura do ponto. A inclinacao de lado nao entra na conta.");
    Measure("##cs", "Ler o chao no caminho a cada (m)", &q.check_step, 1, 0.25f, 5, "%.2f");
    paper::Note("Acha morrinhos e buracos entre os pontos da busca. A estrada pronta e sempre lida a cada 25 cm.");
    ui::Text("Semente (o mesmo numero repete o mesmo caminho)");
    ImGui::SetNextItemWidth(ui::Avail());
    if (ImGui::InputScalar("##seed", ImGuiDataType_U64, &g_seed)) g_rev++;
    ImGui::Checkbox("Sortear a cada calculo", &g_seed_random);
    ImGui::Checkbox("Mostrar no mapa os pontos lidos", &g_show_samples);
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
    if (g_sticks_can) {
        paper::Sub("Varas de marcacao do jogo");
        static const char* const what[] = { "Fincar as varas", "Tirar as varas" };
        int hit = ui::Grid(what);
        if (hit >= 0) g_sticks_ask = hit + 1;
        if (g_sticks_note[0]) ui::Text("%s", g_sticks_note);
        if (g_sticks_length > 0 && (fabs(g_sticks_length - g_snap.length) > 0.01 || fabs(g_sticks_cut - g_snap.cut) > 0.01))
            paper::Note("A estrada mudou: finque de novo para atualizar as varas.");
        else paper::Note("Uma vara em cada estaca, na altura da estrada. As suas varas nao mudam.");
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
        // the whole map when the game says where it ends (a new site reads it again); else a square around the player
        static uintptr_t ov_site = 0;
        if (st && (!g_ov.active || ov_site != st)) {
            if (StartWholeMap(st)) ov_site = st;
            else if (here && !g_ov.active) { StartOverview(me[0], me[2], g_area); ov_site = st; }
        }

        float full = ui::Avail(), side = std::floor(fminf(full, fmaxf(ImGui::GetWindowHeight() * 0.5f, 220 * S)));
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::floor((full - side) * 0.5f));
        DrawMiniMap(side, g_step == S_MARK);
        if (g_ov.active && g_ov.pending > 0)
            ui::Text("Lendo o relevo: %d %% (%.2f m)", (int)(100 - 100.0 * g_ov.pending / (std::max)(1, g_ov.total)), g_ov.c);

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
