// projects.cpp - a project: the marks, the settings and the seed, in a text file next to the DLL; and the settings
// alone, kept from one game to the next.
#include "state.h"

static std::string Folder() {                      // the DLL's
    char dll[MAX_PATH];
    DWORD n = GetModuleFileNameA(g_self, dll, MAX_PATH);
    std::string dir(dll, n);
    return dir.substr(0, dir.find_last_of("\\/") + 1);
}

static std::string ProjectPath() {
    std::string dir = Folder() + "projects\\";
    CreateDirectoryA(dir.c_str(), nullptr);
    std::string name;
    for (const char* c = g_project; *c; c++)
        if (isalnum((unsigned char)*c) || *c == '_' || *c == '-') name += *c;
    if (name.empty()) name = "projeto";
    return dir + name + ".txt";
}

// ------------------------------------------------------------------ settings
static const struct { const char* key; double rp_params::*at; } KEYS[] = {
    { "grade_ideal", &rp_params::grade_ideal }, { "grade_max", &rp_params::grade_max }, { "w_grade", &rp_params::w_grade },
    { "w_curve", &rp_params::w_curve }, { "w_soil", &rp_params::w_soil }, { "road_width", &rp_params::road_width },
    { "cell_coarse", &rp_params::cell_coarse }, { "cell_fine", &rp_params::cell_fine },
    { "station_spacing", &rp_params::station_spacing }, { "jitter", &rp_params::jitter },
    { "w_haul", &rp_params::w_haul }, { "depth_max", &rp_params::depth_max },
    { "fix_tol", &rp_params::fix_tol }, { "min_radius", &rp_params::min_radius }, { "spline_tol", &rp_params::spline_tol },
    { "patch_points", &rp_params::patch_points }, { "patch_reach", &rp_params::patch_reach },
    { "patch_spread", &rp_params::patch_spread }, { "spot_tries", &rp_params::spot_tries },
    { "edge_margin", &rp_params::edge_margin }, { "check_step", &rp_params::check_step },
};

static void WriteSettings(FILE* f) {
    fprintf(f, "balance=%.6f\n", g_balance);
    for (auto& k : KEYS) fprintf(f, "%s=%.6f\n", k.key, g_params.*k.at);
}
static void ReadSetting(const char* key, double v, rp_params* p, float* balance) {
    if (!strcmp(key, "balance")) *balance = (float)v;
    for (auto& k : KEYS) if (!strcmp(key, k.key)) p->*k.at = v;
}
static bool ReadLine(FILE* f, char (&key)[32], char (&val)[200]) {   // false at the end; a line that is not key=value: key empty
    char line[256];
    if (!fgets(line, sizeof line, f)) return false;
    if (sscanf(line, "%31[^=]=%199[^\n]", key, val) != 2) key[0] = val[0] = 0;
    return true;
}

void DefaultSettings() {
    rp_params_default(&g_params);
    g_balance = 0.5f;
}

void SaveSettings() {
    FILE* f = fopen((Folder() + "settings.txt").c_str(), "w");
    if (!f) return;
    WriteSettings(f);
    fprintf(f, "auto=%d\n", g_auto);
    fclose(f);
}

void LoadSettings() {
    DefaultSettings();
    FILE* f = fopen((Folder() + "settings.txt").c_str(), "r");
    if (!f) return;
    char key[32], val[200];
    while (ReadLine(f, key, val)) {
        ReadSetting(key, atof(val), &g_params, &g_balance);
        if (!strcmp(key, "auto")) g_auto = atoi(val) != 0;
    }
    fclose(f);
}

// ------------------------------------------------------------------ projects
void SaveProject() {
    std::string path = ProjectPath();
    FILE* f = fopen(path.c_str(), "w");
    if (!f) { snprintf(g_status, sizeof g_status, "nao consegui gravar %s", path.c_str()); return; }
    fprintf(f, "version=1\nseed=%llu\n", (unsigned long long)g_seed);
    WriteSettings(f);
    if (g_marks.has_a) fprintf(f, "a=%.4f,%.4f\n", g_marks.a.x, g_marks.a.z);
    if (g_marks.has_b) fprintf(f, "b=%.4f,%.4f\n", g_marks.b.x, g_marks.b.z);
    if (g_marks.la.fixed) fprintf(f, "a_height=%.4f\n", g_marks.la.h);
    if (g_marks.lb.fixed) fprintf(f, "b_height=%.4f\n", g_marks.lb.h);
    for (const Guide& g : g_marks.guides) {
        fprintf(f, "guide=%d,%.4f,%.4f,%.4f,%.4f", g.kind, g.x, g.z, g.r, g.s);
        if (g.lv.fixed) fprintf(f, ",%.4f", g.lv.h);
        fprintf(f, "\n");
    }
    fclose(f);
    snprintf(g_status, sizeof g_status, "projeto salvo: %s", path.c_str());
}

void LoadProject() {
    std::string path = ProjectPath();
    FILE* f = fopen(path.c_str(), "r");
    if (!f) { snprintf(g_status, sizeof g_status, "nao encontrei %s", path.c_str()); return; }
    rp_params p; rp_params_default(&p);
    p.w_haul = p.depth_max = 0;                    // a file from before these repeats the road it had
    Marks m;
    unsigned long long seed = g_seed; float bal = g_balance;
    char key[32], val[200];
    while (ReadLine(f, key, val)) {
        ReadSetting(key, atof(val), &p, &bal);
        if (!strcmp(key, "seed")) seed = strtoull(val, nullptr, 10);
        else if (!strcmp(key, "a")) m.has_a = sscanf(val, "%lf,%lf", &m.a.x, &m.a.z) == 2;
        else if (!strcmp(key, "b")) m.has_b = sscanf(val, "%lf,%lf", &m.b.x, &m.b.z) == 2;
        else if (!strcmp(key, "a_height")) m.la = { true, atof(val) };
        else if (!strcmp(key, "b_height")) m.lb = { true, atof(val) };
        else if (!strcmp(key, "guide")) {
            Guide g{};
            int n = sscanf(val, "%d,%lf,%lf,%lf,%lf,%lf", &g.kind, &g.x, &g.z, &g.r, &g.s, &g.lv.h);
            g.lv.fixed = n == 6;
            if (n >= 5) m.guides.push_back(g);
        }
    }
    fclose(f);
    PushUndo();
    g_params = p; g_seed = seed; g_balance = bal; g_seed_random = false;
    g_marks = m;
    snprintf(g_status, sizeof g_status, "projeto carregado (semente %llu): clique Planejar para repetir", seed);
}
