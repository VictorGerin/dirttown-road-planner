// projects.cpp - a project: the marks, the weights and the seed, in a text file next to the DLL.
#include "state.h"

static std::string ProjectPath() {
    char dll[MAX_PATH];
    DWORD n = GetModuleFileNameA(g_self, dll, MAX_PATH);
    std::string dir(dll, n);
    dir = dir.substr(0, dir.find_last_of("\\/") + 1) + "projects\\";
    CreateDirectoryA(dir.c_str(), nullptr);
    std::string name;
    for (const char* c = g_project; *c; c++)
        if (isalnum((unsigned char)*c) || *c == '_' || *c == '-') name += *c;
    if (name.empty()) name = "projeto";
    return dir + name + ".txt";
}

void SaveProject() {
    std::string path = ProjectPath();
    FILE* f = fopen(path.c_str(), "w");
    if (!f) { snprintf(g_status, sizeof g_status, "nao consegui gravar %s", path.c_str()); return; }
    const rp_params& p = g_params;
    fprintf(f, "version=1\nseed=%llu\nbalance=%.6f\n", (unsigned long long)g_seed, g_balance);
    fprintf(f, "grade_ideal=%.6f\ngrade_max=%.6f\nw_grade=%.6f\nw_curve=%.6f\nw_soil=%.6f\n", p.grade_ideal, p.grade_max, p.w_grade, p.w_curve, p.w_soil);
    fprintf(f, "road_width=%.6f\ncell_coarse=%.6f\ncell_fine=%.6f\nstation_spacing=%.6f\njitter=%.6f\n", p.road_width, p.cell_coarse, p.cell_fine, p.station_spacing, p.jitter);
    fprintf(f, "w_haul=%.6f\ndepth_max=%.6f\n", p.w_haul, p.depth_max);
    if (g_marks.has_a) fprintf(f, "a=%.4f,%.4f\n", g_marks.a.x, g_marks.a.z);
    if (g_marks.has_b) fprintf(f, "b=%.4f,%.4f\n", g_marks.b.x, g_marks.b.z);
    for (const Guide& g : g_marks.guides) fprintf(f, "guide=%d,%.4f,%.4f,%.4f,%.4f\n", g.kind, g.x, g.z, g.r, g.s);
    fclose(f);
    snprintf(g_status, sizeof g_status, "projeto salvo: %s", path.c_str());
}

void LoadProject() {
    std::string path = ProjectPath();
    FILE* f = fopen(path.c_str(), "r");
    if (!f) { snprintf(g_status, sizeof g_status, "nao encontrei %s", path.c_str()); return; }
    rp_params p; rp_params_default(&p);
    p.w_haul = p.depth_max = 0;                    // a file from before these repeats the road it had
    std::vector<Guide> gs;
    bool ha = false, hb = false; rp_vec2 a{}, b{};
    unsigned long long seed = g_seed; float bal = g_balance;
    char line[256];
    while (fgets(line, sizeof line, f)) {
        char key[32]; char val[200];
        if (sscanf(line, "%31[^=]=%199[^\n]", key, val) != 2) continue;
        double v = atof(val);
        if (!strcmp(key, "seed")) seed = strtoull(val, nullptr, 10);
        else if (!strcmp(key, "balance")) bal = (float)v;
        else if (!strcmp(key, "grade_ideal")) p.grade_ideal = v;
        else if (!strcmp(key, "grade_max")) p.grade_max = v;
        else if (!strcmp(key, "w_grade")) p.w_grade = v;
        else if (!strcmp(key, "w_curve")) p.w_curve = v;
        else if (!strcmp(key, "w_soil")) p.w_soil = v;
        else if (!strcmp(key, "w_haul")) p.w_haul = v;
        else if (!strcmp(key, "depth_max")) p.depth_max = v;
        else if (!strcmp(key, "road_width")) p.road_width = v;
        else if (!strcmp(key, "cell_coarse")) p.cell_coarse = v;
        else if (!strcmp(key, "cell_fine")) p.cell_fine = v;
        else if (!strcmp(key, "station_spacing")) p.station_spacing = v;
        else if (!strcmp(key, "jitter")) p.jitter = v;
        else if (!strcmp(key, "a")) ha = sscanf(val, "%lf,%lf", &a.x, &a.z) == 2;
        else if (!strcmp(key, "b")) hb = sscanf(val, "%lf,%lf", &b.x, &b.z) == 2;
        else if (!strcmp(key, "guide")) {
            Guide g{};
            if (sscanf(val, "%d,%lf,%lf,%lf,%lf", &g.kind, &g.x, &g.z, &g.r, &g.s) == 5) gs.push_back(g);
        }
    }
    fclose(f);
    PushUndo();
    g_params = p; g_seed = seed; g_balance = bal; g_seed_random = false;
    g_marks.has_a = ha; g_marks.a = a; g_marks.has_b = hb; g_marks.b = b; g_marks.guides = gs;
    snprintf(g_status, sizeof g_status, "projeto carregado (semente %llu): clique Planejar para repetir", seed);
}
