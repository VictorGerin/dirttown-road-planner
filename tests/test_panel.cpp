// test_panel.cpp - the panel without the game: does everything fit at every screen size, and do the marks, the undo
// and the progress work? The panel's own code runs in a Dear ImGui context with no window, with the loader's style.
//   panel_tests.exe            the checks
//   panel_tests.exe <folder>   also draws the three steps to BMP files there
#include "../mod/src/state.h"
#include "../mod/src/ui.h"
#include "../mod/src/game_view.h"
#include "../mod/src/sticks.h"
#include <thread>

static int bad = 0;
static void ok(bool c, const char* what) { printf("%s %s\n", c ? "ok  " : "ERRO", what); if (!c) bad++; }

// ---- a hill for a game
static double Hill(double x, double z) { return 50 + 8 * sin(x / 90) + 5 * cos(z / 70) + 9 * exp(-x * x / 600); }   // and a ridge the road has to cut
static int g_flat = 0;                             // stakes already dug to the grade
static bool g_mound = false;                       // a metre of dirt on stakes 5 to 14: the plan may need no digging at all
namespace ground {
bool Init(const MLApi*) { return true; }
bool Ready() { return true; }
Read Height(uintptr_t, double x, double z, double* h) {
    *h = Hill(x, z);
    for (int i = 5; g_mound && i < 15 && i < (int)g_snap.stakes.size(); i++)
        if (hypot(g_snap.stakes[i].x - x, g_snap.stakes[i].z - z) < 0.01) *h = g_snap.stakes[i].grade + 1;
    for (int i = 0; i < g_flat && i < (int)g_snap.stakes.size(); i++)
        if (hypot(g_snap.stakes[i].x - x, g_snap.stakes[i].z - z) < 0.01) *h = g_snap.stakes[i].grade - 0.05;
    return GOOD;
}
static double g_edge = -5000;                      // the map's low x side
bool Area(uintptr_t, double out[4], double* cell) { *cell = 0.25; out[0] = g_edge; out[1] = -5000; out[2] = out[3] = 5000; return true; }
double Soil(uintptr_t, double, double, double) { return 1; }
}
namespace camera { bool Init(const MLApi*) { return false; } bool Get(uintptr_t, ViewCam*) { return false; } }

// ---- the game's sticks: its rules (256 in a group, none too close to another, an id never used again)
static std::vector<sticks::Stick> g_grp[sticks::GROUPS];
static bool g_grp_road[sticks::GROUPS];
static uint32_t g_next_id = 1;
namespace sticks {
bool Init(const MLApi*) { return true; }
bool Ready() { return true; }
int Read(uintptr_t, int k, Stick* out, bool* road) { std::copy(g_grp[k].begin(), g_grp[k].end(), out); *road = g_grp_road[k]; return (int)g_grp[k].size(); }
bool Apply(uintptr_t, const Edit& e) {
    auto& g = g_grp[e.group];
    if (e.op == MODE) { g_grp_road[e.group] = e.road != 0; return true; }
    if (e.op == PULL) { size_t n = g.size(); std::erase_if(g, [&](const Stick& s) { return s.id == e.id; }); return g.size() < n; }
    if (g.size() >= FULL) return false;
    for (auto& v : g_grp) for (auto& s : v) if (hypot(s.x - e.x, s.z - e.z) < 0.5) return false;
    g.push_back({ e.x, e.z, e.mark, e.mark, 0, g_next_id++ });
    return true;
}
}

static bool g_alt = true;                          // Alt held: most checks use the mouse
bool AltHeld() { return g_alt; }
static int g_free = -1;                            // what the loader was last told about the mouse

static float g_scale = 1;
static ImFont *g_bold, *g_label, *g_black, *g_mono;
static int FakeImGui(MLImGui* o) {
    *o = MLImGui{};
    ImGuiMemAllocFunc a; ImGuiMemFreeFunc f; void* u;
    ImGui::GetAllocatorFunctions(&a, &f, &u);
    o->context = ImGui::GetCurrentContext(); o->alloc = a; o->free = f; o->user = u;
    o->font_bold = g_bold; o->font_regular = g_label; o->font_black = g_black; o->font_mono = o->font_mono_bold = g_mono;
    o->scale = g_scale;
    return 1;
}
static int FakePos(uintptr_t, double p[3]) { p[0] = 20; p[1] = 50; p[2] = 10; return 1; }

static void Style(float k) {                       // the loader's sheet style (kit_spawner.cpp)
    auto r = [k](float v) { return float(int(v * k + 0.5f)); };
    ImGuiStyle& s = ImGui::GetStyle();
    s.WindowRounding = s.ChildRounding = s.FrameRounding = 0;
    s.WindowBorderSize = s.ChildBorderSize = 0;
    s.WindowPadding = ImVec2(r(26), r(20)); s.FramePadding = ImVec2(r(9), r(6.5f));
    s.ItemSpacing = ImVec2(r(8), r(6)); s.ItemInnerSpacing = ImVec2(r(8), r(5));
    s.ScrollbarSize = r(9); s.WindowMinSize = ImVec2(8, 8);
    ImVec4* c = s.Colors; const ImVec4 none(0, 0, 0, 0);
    c[ImGuiCol_Text] = ImGui::ColorConvertU32ToFloat4(paper::kInk);
    c[ImGuiCol_WindowBg] = c[ImGuiCol_ChildBg] = none;
    c[ImGuiCol_FrameBg] = ImVec4(0.16f, 0.14f, 0.09f, 0.12f); c[ImGuiCol_CheckMark] = c[ImGuiCol_Text];
}

static void Frame(float w, float h, ImVec2 mouse = ImVec2(-1, -1), bool down = false, float wheel = 0) {
    ImGuiIO& io = ImGui::GetIO();
    io.DisplaySize = ImVec2(w, h); io.DeltaTime = 1 / 60.0f;
    io.AddMousePosEvent(mouse.x, mouse.y); io.AddMouseButtonEvent(0, down);
    if (wheel) io.AddMouseWheelEvent(0, wheel);
    ImGui::NewFrame();
    OnFrame(1);
    ImGui::Render();
    for (ImTextureData* t : ImGui::GetPlatformIO().Textures)      // what a renderer would do with them
        if (t->Status == ImTextureStatus_WantCreate || t->Status == ImTextureStatus_WantUpdates) {
            t->SetTexID((ImTextureID)(intptr_t)(t->UniqueID + 1)); t->SetStatus(ImTextureStatus_OK);
        } else if (t->Status == ImTextureStatus_WantDestroy) { t->SetTexID(ImTextureID_Invalid); t->SetStatus(ImTextureStatus_Destroyed); }
}

static ImGuiWindow* Find(bool body) {
    for (ImGuiWindow* w : ImGui::GetCurrentContext()->Windows)
        if (body ? strstr(w->Name, "##body") != nullptr : !strcmp(w->Name, "##road_planner")) return w;
    return nullptr;
}

// nothing wider than its window, nothing of the window outside the screen
static bool Fits(float w, float h) {
    ImGuiWindow *a = Find(false), *b = Find(true);
    if (!a || !b) return false;
    bool in = a->Pos.x >= 0 && a->Pos.y >= 0 && a->Pos.x + a->Size.x <= w + 0.5f && a->Pos.y + a->Size.y <= h + 0.5f;
    bool inside = a->DC.CursorMaxPos.x <= a->WorkRect.Max.x + 0.5f && b->DC.CursorMaxPos.x <= b->WorkRect.Max.x + 0.5f &&
                  b->Pos.x + b->Size.x <= a->Pos.x + a->Size.x && b->Pos.y + b->Size.y <= a->Pos.y + a->Size.y;
    if (!in || !inside || ui::g_misfit)
        printf("     %gx%g escala %g passo %d: janela %g,%g %gx%g; conteudo ate %g de %g; textos apertados %d\n", w, h, g_scale, g_step + 1,
               a->Pos.x, a->Pos.y, a->Size.x, a->Size.y, b->DC.CursorMaxPos.x, b->WorkRect.Max.x, ui::g_misfit);
    return in && inside && !ui::g_misfit;
}

// a click on the button with this id in a window: found by asking every few pixels would be slow, so by its rectangle
static bool ClickSeen(const char* label, float w, float h) {
    ImGuiWindow* b = Find(true);
    ImGuiID id = b->GetID(label);
    for (float y = b->InnerRect.Min.y + 3; y < b->InnerRect.Max.y; y += 8)
        for (float x = b->InnerRect.Min.x + 10; x < b->InnerRect.Max.x; x += 60) {
            Frame(w, h, ImVec2(x, y));
            if (ImGui::GetCurrentContext()->HoveredId != id) continue;
            Frame(w, h, ImVec2(x, y), true); Frame(w, h, ImVec2(x, y), false);
            return true;
        }
    return false;
}
static bool Click(const char* label, float w, float h) {   // where the panel is, then from the top down
    if (ClickSeen(label, w, h)) return true;
    ImGuiWindow* b = Find(true);
    for (float y = 0; ; y += b->InnerRect.GetHeight() * 0.7f) {
        b->Scroll.y = y; Frame(w, h); Frame(w, h);
        if (ClickSeen(label, w, h)) return true;
        if (y >= b->ScrollMax.y) break;
    }
    printf("     botao nao encontrado: %s\n", label);
    return false;
}
// a slider of a mark's height (inside PushID(id)), pressed at t (0 to 1) of its width
static bool Drag(int id, float t, float w, float h) {
    ImGuiWindow* b = Find(true);
    ImGuiID want = ImHashStr("##up", 0, b->GetID(id));
    for (float s = 0; ; s += b->InnerRect.GetHeight() * 0.7f) {
        b->Scroll.y = s; Frame(w, h); Frame(w, h);
        for (float y = b->InnerRect.Min.y + 3; y < b->InnerRect.Max.y; y += 8) {
            ImVec2 at(b->WorkRect.Min.x + 7 + (b->WorkRect.GetWidth() - 14) * t, y);
            Frame(w, h, at);
            if (ImGui::GetCurrentContext()->HoveredId != want) continue;
            Frame(w, h, at, true); Frame(w, h, at, true); Frame(w, h, at);
            return true;
        }
        if (s >= b->ScrollMax.y) return false;
    }
}

// ---- a small renderer, to look at the panel
static void Draw(const char* path, int W, int H) {
    std::vector<float> px((size_t)W * H * 3, 0.45f);
    ImDrawData* d = ImGui::GetDrawData();
    for (ImDrawList* l : d->CmdLists)
        for (const ImDrawCmd& c : l->CmdBuffer) {
            ImTextureID tid = c.GetTexID(); ImTextureData* tex = nullptr;
            for (ImTextureData* t : ImGui::GetPlatformIO().Textures) if (t->TexID == tid) tex = t;
            for (unsigned e = 0; e + 2 < c.ElemCount; e += 3) {
                const ImDrawVert* v[3];
                for (int k = 0; k < 3; k++) v[k] = &l->VtxBuffer[(int)(c.VtxOffset + l->IdxBuffer[(int)(c.IdxOffset + e + k)])];
                ImVec2 A = v[0]->pos, B = v[1]->pos, C = v[2]->pos;
                float area = (B.x - A.x) * (C.y - A.y) - (C.x - A.x) * (B.y - A.y);
                if (area == 0) continue;
                int x0 = (int)fmaxf(fmaxf(0, c.ClipRect.x), fminf(A.x, fminf(B.x, C.x))), x1 = (int)fminf(fminf((float)W, c.ClipRect.z), fmaxf(A.x, fmaxf(B.x, C.x)) + 1);
                int y0 = (int)fmaxf(fmaxf(0, c.ClipRect.y), fminf(A.y, fminf(B.y, C.y))), y1 = (int)fminf(fminf((float)H, c.ClipRect.w), fmaxf(A.y, fmaxf(B.y, C.y)) + 1);
                for (int y = y0; y < y1; y++) for (int x = x0; x < x1; x++) {
                    float qx = x + 0.5f, qy = y + 0.5f;
                    float b1 = ((qx - A.x) * (C.y - A.y) - (C.x - A.x) * (qy - A.y)) / area, b2 = ((B.x - A.x) * (qy - A.y) - (qx - A.x) * (B.y - A.y)) / area, b0 = 1 - b1 - b2;
                    if (b0 < 0 || b1 < 0 || b2 < 0) continue;
                    float u = b0 * v[0]->uv.x + b1 * v[1]->uv.x + b2 * v[2]->uv.x, t = b0 * v[0]->uv.y + b1 * v[1]->uv.y + b2 * v[2]->uv.y;
                    float a = 1;
                    if (tex) {
                        int tx = ImClamp((int)(u * tex->Width), 0, tex->Width - 1), ty = ImClamp((int)(t * tex->Height), 0, tex->Height - 1);
                        const unsigned char* q = (const unsigned char*)tex->GetPixelsAt(tx, ty);
                        a = (tex->BytesPerPixel == 4 ? q[3] : q[0]) / 255.0f;
                    }
                    float ch[4];
                    for (int k = 0; k < 4; k++) ch[k] = (b0 * ((v[0]->col >> (8 * k)) & 255) + b1 * ((v[1]->col >> (8 * k)) & 255) + b2 * ((v[2]->col >> (8 * k)) & 255)) / 255;
                    a *= ch[3];
                    float* p = &px[((size_t)y * W + x) * 3];
                    for (int k = 0; k < 3; k++) p[k] = p[k] * (1 - a) + ch[k] * a;
                }
            }
        }
    int row = (W * 3 + 3) & ~3, size = 54 + row * H;
    std::vector<unsigned char> f((size_t)size, 0);
    auto u32 = [&](int at, int v) { memcpy(&f[at], &v, 4); };
    f[0] = 'B'; f[1] = 'M'; u32(2, size); u32(10, 54); u32(14, 40); u32(18, W); u32(22, H); f[26] = 1; f[28] = 24;
    for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) for (int k = 0; k < 3; k++)
        f[54 + (size_t)row * (H - 1 - y) + x * 3 + k] = (unsigned char)(fminf(px[((size_t)y * W + x) * 3 + 2 - k], 1) * 255);
    if (FILE* o = fopen(path, "wb")) { fwrite(f.data(), 1, f.size(), o); fclose(o); }
}

int main(int argc, char** argv) {
    setvbuf(stdout, nullptr, _IONBF, 0);
    SetUnhandledExceptionFilter([](EXCEPTION_POINTERS* e) -> LONG {   // say where (link with /MAP), do not die in silence
        printf("ERRO queda %08lX em +%llX\n", e->ExceptionRecord->ExceptionCode,
               (unsigned long long)((char*)e->ExceptionRecord->ExceptionAddress - (char*)GetModuleHandleA(nullptr)));
        TerminateProcess(GetCurrentProcess(), 3);
        return 0;
    });
    static MLApi api{};
    api.ImGui = FakeImGui; api.PlayerPos = FakePos;
    api.FreeMouse = [](const char*, int on) { g_free = on; }; api.Toast = [](const char*) {}; api.NoticeBottom = [] { return 0.0f; };
    api.Log = [](const char*, const char*, ...) {};
    ml = &api;
    rp_params_default(&g_params);
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr; io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures | ImGuiBackendFlags_RendererHasVtxOffset;
    auto font = [&](const char* f) {
        std::string p = std::string("C:\\Windows\\Fonts\\") + f;
        return GetFileAttributesA(p.c_str()) != INVALID_FILE_ATTRIBUTES ? io.Fonts->AddFontFromFileTTF(p.c_str(), 16) : io.Fonts->AddFontDefault();
    };
    g_label = font("arial.ttf"); g_bold = font("arialbd.ttf"); g_black = font("ariblk.ttf"); g_mono = font("courbd.ttf");   // wider than the game's Roboto
    g_open = true; g_site = 1; g_show_world = false;

    // ---- marks and undo
    Style(1);
    Frame(1920, 1080); Frame(1920, 1080);
    ok(Click("Marcar o inicio aqui onde estou", 1920, 1080) && g_marks.has_a && !g_marks.has_b, "botao marca o inicio onde estou");
    ok(Click("Marcar o fim aqui onde estou", 1920, 1080) && g_marks.has_b, "o mesmo botao marca o fim");
    Undo();
    ok(g_marks.has_a && !g_marks.has_b, "desfazer tira so o fim");
    g_marks.a = { -300, -250 }; SetEnd(320, 280);
    AddGuide(RP_GUIDE_VIA, 0, 100); AddGuide(RP_GUIDE_AVOID, 100, -100);
    ok(Click("Limpar sugestoes", 1920, 1080) && g_marks.guides.empty(), "limpar sugestoes apaga todas");
    ok(Click("Desfazer", 1920, 1080) && g_marks.guides.size() == 2, "desfazer traz todas de volta");
    ImGuiWindow* body = Find(true);
    ImVec2 mid(body->Pos.x + body->Size.x * 0.5f, body->Pos.y + 100);
    g_tool = T_VIA;
    Frame(1920, 1080, mid); Frame(1920, 1080, mid, true); Frame(1920, 1080, mid);
    ok(g_marks.guides.size() == 3, "passo 1: clicar no mapa marca");
    g_step = S_BUILD;
    Frame(1920, 1080, mid); Frame(1920, 1080, mid, true); Frame(1920, 1080, mid);
    ok(g_marks.guides.size() == 3, "passo 3: clicar no mapa nao marca nada");
    g_step = S_MARK;

    // ---- the mouse: the camera's, and the panel's only while Alt is held
    g_alt = false;
    Frame(1920, 1080, mid);
    ok(g_free == 0, "sem Alt a camera fica livre");
    Frame(1920, 1080, mid, true); Frame(1920, 1080, mid);
    ok(g_marks.guides.size() == 3, "sem Alt o clique nao mexe no painel");
    float zoom = g_zoom;
    for (int i = 0; i < 2; i++) Frame(1920, 1080, mid, false, 1);
    ok(g_zoom == zoom, "sem Alt a roda nao mexe no mapa");
    g_alt = true;
    Frame(1920, 1080, mid);
    ok(g_free == 1, "com Alt o mouse e do painel");
    Frame(1920, 1080, mid); Frame(1920, 1080, mid, true);
    g_alt = false;
    Frame(1920, 1080, mid, true);
    ok(g_free == 1, "soltar Alt no meio de um arraste nao larga o mouse");
    Frame(1920, 1080, mid); Frame(1920, 1080, mid);
    ok(g_free == 0 && g_marks.guides.size() == 4, "o arraste termina e a camera volta");
    Undo();
    g_alt = true; Frame(1920, 1080);
    ok(Click("###proj", 1920, 1080), "abre o projeto");
    Frame(1920, 1080); Find(true)->Scroll.y = 1e6f; Frame(1920, 1080); Frame(1920, 1080);
    ok(Click("##proj", 1920, 1080), "clica no nome do projeto");
    g_alt = false;
    Frame(1920, 1080); Frame(1920, 1080);
    ok(g_free == 1, "digitando, o mouse espera");
    io.AddKeyEvent(ImGuiKey_Enter, true); Frame(1920, 1080); io.AddKeyEvent(ImGuiKey_Enter, false); Frame(1920, 1080); Frame(1920, 1080);
    ok(g_free == 0, "Enter termina o texto e a camera volta");
    g_alt = true; Frame(1920, 1080);
    Click("###proj", 1920, 1080); Frame(1920, 1080); Find(true)->Scroll.y = 0; Frame(1920, 1080);
    Undo();
    Marks before = g_marks;
    ok(strstr(MarkNext(1, 2), "novo inicio") && g_marks.has_a && !g_marks.has_b && Undo() && g_marks.has_b && g_marks.b.x == before.b.x, "com os dois marcados, recomeca (e desfaz)");

    // ---- plan it on the hill, then look at the panel with all its text
    std::thread worker(Worker);
    ok(Click("Planejar a estrada", 1920, 1080), "planejar");
    bool done = false;
    for (int i = 0; i < 3000 && !done; i++) {
        ReadGround(1); Sleep(5);
        std::lock_guard<std::mutex> lk(g_mx); done = g_snap.done;
    }
    ok(done && g_step == S_ADJUST, "o plano termina e o painel vai para o passo 2");
    g_quit = true; worker.join();
    for (int i = 0; i < 400 && g_ov.pending > 0; i++) ReadGround(1);

    int natural = 0;
    for (auto& s : g_snap.stakes) natural += fabs(s.grade - Hill(s.x, s.z)) <= ON_GRADE;
    Sleep(110); BuildWorld(1);
    ok(World()->done == natural && World()->live, "conta as estacas que ja estao na altura");
    g_flat = 7; g_mound = true;
    Sleep(110); BuildWorld(1);
    auto w = World();
    bool seven = true; for (int i = 0; i < 7; i++) seven &= w->posts[i].done;
    ok(seven && w->done >= 7 && !w->posts[7].done, "estaca nivelada fica pronta sozinha");
    double d; int next = NextStake(*w, w->posts[2].x, w->posts[2].z, &d);
    printf("     %d de %d prontas, proxima E%d a %.1f m\n", w->done, (int)w->posts.size(), next, d);
    ok(next >= 7 && d > 1, "a seta pula as estacas prontas");
    g_flat = 1 << 20; Sleep(110); BuildWorld(1);
    ok(World()->done == (int)w->posts.size() && NextStake(*World(), 0, 0, nullptr) < 0, "tudo na altura: estrada pronta");
    g_flat = 7; Sleep(110); BuildWorld(1);

    // ---- the dirt: the checkbox, the other end, the project file
    ok(g_snap.stakes.size() > 2 && g_params.w_haul == 1, "cortar primeiro vem ligado");
    g_step = S_ADJUST; Frame(1920, 1080); Frame(1920, 1080);
    g_auto = false;
    int rev = g_rev;
    ok(Click("Cortar primeiro, aterrar depois", 1920, 1080) && g_params.w_haul == 0 && g_rev == rev + 1, "a caixa desliga e pede novo plano");
    ok(g_params.depth_max == 0.5 && Click("Evitar cortes fundos", 1920, 1080) && g_params.depth_max == 0, "evitar cortes fundos vem ligado e desliga");
    g_params.depth_max = 0.7; SaveProject(); g_params.depth_max = 0; LoadProject();
    ok(fabs(g_params.depth_max - 0.7) < 1e-6, "o projeto guarda o limite de corte");
    SaveProject(); g_params.w_haul = 1; LoadProject();
    ok(g_params.w_haul == 0, "o projeto guarda a escolha");
    g_params.w_haul = 1; SaveProject(); g_params.w_haul = 0; LoadProject();
    ok(g_params.w_haul == 1, "e guarda ligada tambem");

    // ---- named choices, the way back to the defaults, the settings file
    ok(Click("Trilha", 1920, 1080) && g_params.road_width == 4 && g_params.grade_max == 0.18, "Trilha muda largura e subida");
    g_params.w_curve = 4; g_balance = 0.95f;
    SaveSettings(); DefaultSettings();
    ok(g_params.road_width == 6 && g_params.w_curve == 1.5, "o padrao volta");
    LoadSettings();
    ok(g_params.road_width == 4 && g_params.w_curve == 4 && fabsf(g_balance - 0.95f) < 1e-5f && !g_auto, "os ajustes ficam para o proximo jogo");
    ok(Click("Voltar ao padrao", 1920, 1080) && g_params.road_width == 6 && g_balance == 0.5f, "o botao volta ao padrao");
    g_params.depth_max = 0.7;

    // ---- the height of the marks
    size_t undos = g_undo.size();
    ok(Drag(0, 0.7f, 1920, 1080) && g_marks.la.fixed && fabs(g_marks.la.h - Hill(g_marks.a.x, g_marks.a.z) - 2) < 0.11, "a altura do inicio: 2 m acima do chao");
    ok(g_undo.size() == undos + 1, "um arraste e um passo do desfazer");
    ok(Drag(1000, 0.4f, 1920, 1080) && g_marks.lb.fixed && g_marks.lb.h < Hill(g_marks.b.x, g_marks.b.z) - 0.9, "a altura do fim: 1 m abaixo");
    ok(Drag(1, 0.6f, 1920, 1080), "a altura de um ponto de passagem");
    Marks high = g_marks;
    SaveProject(); g_marks.la = g_marks.lb = {}; for (Guide& q : g_marks.guides) q.lv = {}; LoadProject();
    bool kept = g_marks.la.fixed && g_marks.lb.fixed && fabs(g_marks.la.h - high.la.h) < 1e-3 && fabs(g_marks.lb.h - high.lb.h) < 1e-3;
    for (size_t i = 0; i < high.guides.size(); i++) kept &= g_marks.guides[i].lv.fixed == high.guides[i].lv.fixed;
    ok(kept, "o projeto guarda as alturas");

    // ---- a change plans again by itself, the road gets to the height, and the last result stays to compare
    Snapshot found = g_snap;
    g_auto = true; g_flat = 0; g_mound = false; g_quit = false;
    { std::thread again(Worker);
      Frame(1920, 1080);
      ok(!g_snap.done && g_before.has && g_before.length == found.length, "mudou, recalcula sozinho");
      bool ready = false;
      for (int i = 0; i < 3000 && !ready; i++) { ReadGround(1); Sleep(5); std::lock_guard<std::mutex> lk(g_mx); ready = g_snap.done; }
      g_quit = true; again.join();
      ok(ready && fabs(g_snap.stakes.front().grade - high.la.h) < 0.1 && fabs(g_snap.stakes.back().grade - high.lb.h) < 0.1, "a estrada comeca e termina na altura pedida"); }
    Frame(1920, 1080);
    ok(g_snap.done, "e nao recalcula sem mudanca");
    g_auto = false;
    Sleep(110); BuildWorld(1);
    {   // ---- the game's own sticks, one at every stake
        g_grp[0].push_back({ 5000, 5000, 1, 1, 0, g_next_id++ });       // the player's
        auto run = [](int ask) { g_sticks_ask = ask; for (int i = 0; i < 400; i++) PlantTick(1); };
        auto fits = [] {
            if (g_grp[1].size() != g_snap.stakes.size() || !g_grp_road[1]) return false;
            for (size_t i = 0; i < g_grp[1].size(); i++)
                if (fabs(g_grp[1][i].x - g_snap.stakes[i].x) > 0.01 || fabs(g_grp[1][i].mark - g_snap.stakes[i].grade) > 0.001) return false;
            return true;
        };
        PlantTick(1);
        run(1);
        ok(fits() && g_grp[0].size() == 1, "uma vara em cada estaca, na altura da estrada, numa cor vazia");
        uint32_t id = g_grp[1].front().id;
        run(1);
        ok(fits() && g_grp[1].front().id != id, "fincar de novo troca as varas, sem repetir");
        Snapshot was = g_snap;
        for (auto& s : g_snap.stakes) { s.x += 3; s.grade += 1; }
        run(1);
        ok(fits(), "estrada nova: as varas antigas saem");
        PlantTick(2); PlantTick(1);                                   // the map loaded again: what was planted is forgotten
        run(1);
        ok(fits(), "depois de recarregar o mapa, as varas da mesma estrada sao reconhecidas");
        g_snap = was;
        run(2);
        ok(g_grp[1].empty() && g_grp[0].size() == 1, "tirar leva so as varas do mod");
        for (int k = 1; k < sticks::GROUPS; k++) g_grp[k].push_back({ 6000.f + k * 9, 0, 1, 1, 0, g_next_id++ });
        run(1);
        size_t total = 0; for (auto& g : g_grp) total += g.size();
        ok(total == 8 && strstr(g_sticks_note, "8 cores"), "sem cor vazia, nao mexe nas varas do jogador");
        for (int k = 1; k < sticks::GROUPS; k++) g_grp[k].clear();
        while (g_snap.stakes.size() <= 300) { rp_stake s = g_snap.stakes.back(); s.x += 5; g_snap.stakes.push_back(s); }
        run(1);
        ok(g_grp[1].size() == 256 && strstr(g_sticks_note, "Faltaram"), "estrada longa: para em 256 e avisa");
        g_snap = was; g_grp[1].clear();
        g_sticks_can = true; g_step = S_BUILD;
        Find(true)->Scroll.y = 0; Frame(1920, 1080); Frame(1920, 1080);
        ok(Click("Fincar as varas", 1920, 1080) && g_sticks_ask == 1, "botao pede as varas");
        g_sticks_ask = 0;
        snprintf(g_sticks_note, sizeof g_sticks_note, "256 varas no grupo amarelo (Yellow). Faltaram 999: cada cor aceita 256. Aumente a distancia entre estacas.");
        g_step = S_ADJUST; Frame(1920, 1080);
    }
    {   // the map ends just past the marks: the plan knows it and the whole width stays inside
        double sides[4]; std::copy(g_land, g_land + 4, sides); bool had = g_has_land; Snapshot was = g_snap; Marks m = g_marks; int rev = g_plan_rev;
        double lo = fmin(g_marks.a.x, g_marks.b.x) - 20;
        g_marks.guides.clear(); g_has_land = true;
        g_land[0] = lo; g_land[1] = -5000; g_land[2] = g_land[3] = 5000;
        StartPlan();
        rp_request q[256];
        for (int guard = 0; g_rt && rp_route_status(g_rt) < RP_DONE && guard < 200000; guard++) {
            int n = rp_route_requests(g_rt, q, 256);
            for (int i = 0; i < n; i++) rp_route_supply(g_rt, q[i].id, Hill(q[i].x, q[i].z), 1);
            rp_route_step(g_rt);
        }
        const rp_result* r = rp_route_result(g_rt);
        double least = 1e9;
        for (int i = 0; i < r->path_count; i++) least = fmin(least, r->path[i].x - lo - 0.5 * g_params.road_width);
        ok(r->ground_count > 3 * r->length, "o chao entre as estacas e lido na celula do jogo");
        ok(rp_route_status(g_rt) == RP_DONE && least >= g_params.edge_margin - 1e-6, "a pista inteira fica dentro do mapa, com a margem");
        rp_route_destroy(g_rt); g_rt = nullptr;
        std::copy(sides, sides + 4, g_land); g_has_land = had; g_snap = was; g_marks = m; g_plan_rev = rev;
    }
    Marks fwd = g_marks;
    found = g_snap;
    g_plan_rev = g_rev;
    g_snap.missing = 1234; g_snap.missing_back = 300; g_snap.short_at = 128;
    Find(true)->Scroll.y = 0; Frame(1920, 1080); Find(true)->Scroll.y = 1e6f; Frame(1920, 1080); Frame(1920, 1080);
    ok(Click("Comecar pelo outro lado", 1920, 1080) && g_marks.a.x == fwd.b.x && g_marks.b.z == fwd.a.z &&
       g_marks.guides.front().x == fwd.guides.back().x && !g_snap.done, "comecar pelo outro lado troca as pontas e planeja");
    Undo();
    ok(g_marks.a.x == fwd.a.x && g_marks.la.h == fwd.la.h && g_marks.guides.front().x == fwd.guides.front().x, "desfazer volta as pontas");
    rp_route_destroy(g_rt); g_rt = nullptr;
    g_snap = found; g_snap.deep_cut = g_snap.deep_fill = 12.34; g_snap.cut_at = g_snap.fill_at = 128; g_snap.missing = 1234; g_snap.missing_back = 300; g_snap.short_at = 128; g_snap.off_mark = 12.3; g_snap.off_at = 128; g_snap.side = 12345; g_snap.edge = -12;   // the longest texts, for the layout
    g_plan_rev = g_rev;
    Find(true)->Scroll.y = 0;

    std::vector<float> relief; relief.swap(g_ov.h);   // the relief has no part in the layout and is the slow part to draw
    // ---- every screen, every step, with the parts open and closed, the window narrow and wide
    struct { float w, h, s; } screens[] = { { 1280, 720, 0.8f }, { 1366, 768, 0.8f }, { 1280, 800, 1 }, { 1920, 1080, 1 }, { 2560, 1080, 1 }, { 3440, 1440, 1.25f },
                                            { 2560, 1440, 1.25f }, { 2560, 1600, 1.25f }, { 3840, 2160, 2 }, { 800, 600, 0.8f }, { 1024, 600, 1.5f } };
    int tried = 0, wrong = 0;
    auto all = [&](const char* what) {
        int was = wrong;
        for (auto& s : screens) {
            g_scale = s.s; Style(s.s);
            for (float ww : { 100.0f, 540 * s.s, 9000.0f })                 // dragged to the narrowest, normal, the widest
                for (ImVec2 at : { ImVec2(40, 40), ImVec2(-500, -500), ImVec2(9000, 9000) })
                    for (g_step = 0; g_step < 3; g_step++)
                        for (g_tool = 0; g_tool < (g_step ? 1 : 6); g_tool++) {
                            if (ImGuiWindow* p = Find(false)) { ImGui::SetWindowPos(p, at); ImGui::SetWindowSize(p, ImVec2(ww, 900 * s.s)); }
                            for (int f = 0; f < 3; f++) { ui::g_misfit = 0; Frame(s.w, s.h); }
                            tried++;
                            if (!Fits(s.w, s.h) && ++wrong > 8) break;
                        }
        }
        ok(wrong == was, what);
    };
    g_new_forbid = false;
    all("nada sai do painel nem da tela, partes fechadas");
    g_scale = 1; Style(1);
    ImGui::SetWindowPos(Find(false), ImVec2(40, 40)); ImGui::SetWindowSize(Find(false), ImVec2(700, 1050));
    const char* folds[3][2] = { { "###map", "###proj" }, { "###adv", nullptr }, { nullptr, nullptr } };
    for (int s = 0; s < 3; s++) for (const char* f : folds[s]) if (f) {
        g_step = s; g_tool = 0;
        Frame(1920, 1080); Find(true)->Scroll.y = s == S_ADJUST ? 1e6f : 0; Frame(1920, 1080); Frame(1920, 1080);
        ok(Click(f, 1920, 1080), f);
    }
    all("nada sai do painel nem da tela, partes abertas");
    printf("     %d combinacoes de tela, largura, posicao e passo\n", tried);

    relief.swap(g_ov.h);
    // ---- the wheel over the map zooms and does not scroll the panel
    g_scale = 1; Style(1); g_step = S_ADJUST; g_zoom = 1;
    ImGui::SetWindowPos(Find(false), ImVec2(40, 40)); ImGui::SetWindowSize(Find(false), ImVec2(540, 500));
    Frame(1920, 1080); Frame(1920, 1080);
    mid = ImVec2(Find(true)->Pos.x + Find(true)->Size.x * 0.5f, Find(true)->Pos.y + 80);
    Find(true)->Scroll.y = 0;
    for (int i = 0; i < 3; i++) Frame(1920, 1080, mid);
    for (int i = 0; i < 5; i++) Frame(1920, 1080, mid, false, -1);
    ok(Find(true)->Scroll.y == 0, "roda sobre o mapa nao rola o painel");
    for (int i = 0; i < 2; i++) Frame(1920, 1080, mid, false, 1);
    ok(g_zoom > 1, "roda sobre o mapa da zoom");
    g_zoom = 1; g_panx = g_panz = 0;

    if (argc > 1)
        for (int small = 0; small < 2; small++)
            for (g_step = 0; g_step < 3; g_step++) {
                int W = small ? 340 : 600, H = small ? 720 : 1080;
                g_scale = small ? 0.8f : 1; Style(g_scale); g_tool = T_START;
                ImGui::SetWindowPos(Find(false), ImVec2(small ? 10.f : 30.f, 30)); ImGui::SetWindowSize(Find(false), ImVec2(small ? 304.f : 540.f, small ? 680.f : 1000.f));
                for (int i = 0; i < 3; i++) Frame((float)W, (float)H);
                char p[300]; snprintf(p, sizeof p, "%s\\painel_%s%d.bmp", argv[1], small ? "pequeno" : "", g_step + 1);
                Draw(p, W, H);
                if (g_step != S_ADJUST) continue;          // longer than the screen: its other pages too
                for (int page = 1; page < 4; page++) {
                    Find(true)->Scroll.y = page * 0.9f * Find(true)->InnerRect.GetHeight();
                    for (int i = 0; i < 2; i++) Frame((float)W, (float)H);
                    snprintf(p, sizeof p, "%s\\painel_%s2%c.bmp", argv[1], small ? "pequeno" : "", 'a' + page);
                    Draw(p, W, H);
                }
                Find(true)->Scroll.y = 0;
            }
    printf(bad ? "%d ERROS\n" : "painel: tudo ok\n", bad);
    return bad ? 1 : 0;
}
