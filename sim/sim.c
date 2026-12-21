/* sim.c - runs the planner on a synthetic site, outside the game.
 *
 *   rp_sim [--seed N] [--alts K] [--balance 0..1] [--gmax 0.12] [--coarse 32] [--fine 4]
 *          [--ax X --az Z --bx X --bz Z] [--budget 300] [--terrain T] [--out DIR]
 *          [--via X,Z]... [--prefer X,Z,R,S]... [--avoid X,Z,R[,S]]...   (S: prefer 0..0.9; avoid 0 = proibido)
 *
 * Writes, per alternative (seed, seed+1, ...):
 *   DIR/plan_<seed>.bmp     hillshade, samples coloured by level, the road in red, stakes in white
 *   DIR/profile_<seed>.bmp  terrain (brown) and designed grade (red) along the road
 *   DIR/stakes_<seed>.csv   station, x, z, terrain, grade, delta (+ fill / - cut)
 * and prints a summary. --budget is how many heights the "game" answers per tick (60 ticks/s).
 */
#include "rp.h"
#include "terrain.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAP 1024

typedef struct { int w, h; unsigned char* px; } image;

static image img_new(int w, int h) {
    image im = { w, h, (unsigned char*)calloc((size_t)w * h * 3, 1) };
    return im;
}
static void img_set(image* im, int x, int y, int r, int g, int b) {
    if (x < 0 || y < 0 || x >= im->w || y >= im->h) return;
    unsigned char* p = im->px + ((size_t)y * im->w + x) * 3;
    p[0] = (unsigned char)b; p[1] = (unsigned char)g; p[2] = (unsigned char)r;
}
static void img_dot(image* im, int x, int y, int rad, int r, int g, int b) {
    for (int dy = -rad; dy <= rad; dy++)
        for (int dx = -rad; dx <= rad; dx++)
            if (dx * dx + dy * dy <= rad * rad) img_set(im, x + dx, y + dy, r, g, b);
}
static void img_line(image* im, double x0, double y0, double x1, double y1, int thick, int r, int g, int b) {
    double len = hypot(x1 - x0, y1 - y0);
    int n = (int)(len * 2) + 1;
    for (int i = 0; i <= n; i++) {
        double t = (double)i / n;
        img_dot(im, (int)(x0 + (x1 - x0) * t), (int)(y0 + (y1 - y0) * t), thick, r, g, b);
    }
}
static int img_save(const image* im, const char* path) {
    FILE* f = fopen(path, "wb");
    if (!f) return 0;
    int row = (im->w * 3 + 3) & ~3;
    unsigned size = 54u + (unsigned)row * im->h;
    unsigned char hd[54] = { 'B', 'M' };
    hd[2] = size; hd[3] = size >> 8; hd[4] = size >> 16; hd[5] = size >> 24;
    hd[10] = 54; hd[14] = 40;
    hd[18] = im->w; hd[19] = im->w >> 8; hd[22] = im->h; hd[23] = im->h >> 8;
    hd[26] = 1; hd[28] = 24;
    fwrite(hd, 1, 54, f);
    unsigned char pad[3] = { 0 };
    for (int y = im->h - 1; y >= 0; y--) { /* bottom-up */
        fwrite(im->px + (size_t)y * im->w * 3, 1, (size_t)im->w * 3, f);
        fwrite(pad, 1, (size_t)(row - im->w * 3), f);
    }
    fclose(f);
    return 1;
}

static void draw_base(image* im, const sim_terrain* t) {
    for (int y = 0; y < MAP; y++)
        for (int x = 0; x < MAP; x++) {
            double h = sim_height(t, x, y);
            double hx = sim_height(t, x + 1, y) - h, hz = sim_height(t, x, y + 1) - h;
            double shade = 0.55 + 0.45 * (-hx * 0.7 - hz * 0.7) / sqrt(1 + hx * hx + hz * hz) * 2.0;
            if (shade < 0.1) shade = 0.1;
            if (shade > 1) shade = 1;
            double e = (h - 70) / 60.0;
            if (e < 0) e = 0;
            if (e > 1) e = 1;
            int r = (int)((90 + 120 * e) * shade), g = (int)((130 + 70 * e) * shade), b = (int)((80 + 40 * e) * shade);
            double so = sim_soil(t, x, y);
            if (so > 2.9) { r = (int)(150 * shade); g = (int)(150 * shade); b = (int)(160 * shade); }
            else if (so > 2) { r = (int)(110 * shade); g = (int)(90 * shade); b = (int)(60 * shade); }
            img_set(im, x, y, r, g, b);
        }
}

int main(int argc, char** argv) {
    rp_params p;
    rp_params_default(&p);
    int alts = 1, budget = 300;
    double balance = -1;
    uint32_t tseed = 7;
    int old_road = 0;
    double bumps = 0;
    rp_vec2 a = { 80, 120 }, b = { 930, 900 };
    const char* out = "out";
    rp_guide guides[64];
    int ng = 0;
    for (int i = 1; i + 1 < argc; i += 2) {
        const char* k = argv[i]; const char* v = argv[i + 1];
        if (!strcmp(k, "--seed")) p.seed = strtoull(v, 0, 10);
        else if (!strcmp(k, "--alts")) alts = atoi(v);
        else if (!strcmp(k, "--balance")) balance = atof(v);
        else if (!strcmp(k, "--gmax")) p.grade_max = atof(v);
        else if (!strcmp(k, "--gideal")) p.grade_ideal = atof(v);
        else if (!strcmp(k, "--curve")) p.w_curve = atof(v);
        else if (!strcmp(k, "--coarse")) p.cell_coarse = atof(v);
        else if (!strcmp(k, "--fine")) p.cell_fine = atof(v);
        else if (!strcmp(k, "--jitter")) p.jitter = atof(v);
        else if (!strcmp(k, "--haul")) p.w_haul = atof(v);
        else if (!strcmp(k, "--depth")) p.depth_max = atof(v);
        else if (!strcmp(k, "--width")) p.road_width = atof(v);
        else if (!strcmp(k, "--points")) p.patch_points = atof(v);
        else if (!strcmp(k, "--reach")) p.patch_reach = atof(v);
        else if (!strcmp(k, "--spread")) p.patch_spread = atof(v);
        else if (!strcmp(k, "--spots")) p.spot_tries = atof(v);
        else if (!strcmp(k, "--edge")) { p.has_area = 1; p.area_x1 = p.area_z1 = 1024; p.edge_margin = atof(v); }
        else if (!strcmp(k, "--check")) p.check_step = atof(v);
        else if (!strcmp(k, "--ground")) p.ground_step = atof(v);
        else if (!strcmp(k, "--rounds")) p.check_rounds = atof(v);
        else if (!strcmp(k, "--bumps")) bumps = atof(v);
        else if (!strcmp(k, "--road")) old_road = atoi(v);
        else if (!strcmp(k, "--budget")) budget = atoi(v);
        else if (!strcmp(k, "--terrain")) tseed = (uint32_t)atoi(v);
        else if (!strcmp(k, "--ax")) a.x = atof(v);
        else if (!strcmp(k, "--az")) a.z = atof(v);
        else if (!strcmp(k, "--bx")) b.x = atof(v);
        else if (!strcmp(k, "--bz")) b.z = atof(v);
        else if (!strcmp(k, "--out")) out = v;
        else if ((!strcmp(k, "--via") || !strcmp(k, "--prefer") || !strcmp(k, "--avoid")) && ng < 64) {
            rp_guide g = { 0 };
            g.kind = !strcmp(k, "--via") ? RP_GUIDE_VIA : !strcmp(k, "--prefer") ? RP_GUIDE_PREFER : RP_GUIDE_AVOID;
            g.strength = g.kind == RP_GUIDE_PREFER ? 0.6 : 0.0;
            g.radius = 40;
            sscanf(v, "%lf,%lf,%lf,%lf", &g.x, &g.z, &g.radius, &g.strength);
            guides[ng++] = g;
        }
        else { fprintf(stderr, "opcao desconhecida: %s\n", k); return 2; }
    }
    if (balance >= 0) rp_params_balance(&p, balance);
    sim_terrain T = { tseed, old_road, bumps };

    image base = img_new(MAP, MAP);
    draw_base(&base, &T);

    printf("seed  | comprimento | corte m3 | aterro m3 | rampa max | amostras | ticks | custo | falta terra | do fim p/ o inicio | tentativas\n");
    printf("------+-------------+----------+-----------+-----------+----------+-------+---------\n");
    uint64_t seed0 = p.seed;
    for (int alt = 0; alt < alts; alt++) {
        p.seed = seed0 + (uint64_t)alt;
        rp_route* pl = rp_route_create(&p, a, b, guides, ng);
        rp_request* req = (rp_request*)malloc(sizeof(rp_request) * (size_t)budget);
        int ticks = 0;
        while (rp_route_status(pl) == RP_SAMPLING || rp_route_status(pl) == RP_READY) {
            int n = rp_route_requests(pl, req, budget); /* one game tick answers `budget` heights */
            for (int i = 0; i < n; i++)
                rp_route_supply(pl, req[i].id, sim_height(&T, req[i].x, req[i].z), sim_soil(&T, req[i].x, req[i].z));
            if (n) ticks++;
            rp_route_step(pl);
        }
        free(req);
        if (rp_route_status(pl) != RP_DONE) {
            printf("%5llu | falhou: %s\n", (unsigned long long)p.seed, rp_route_text(pl));
            rp_route_destroy(pl);
            continue;
        }
        const rp_result* r = rp_route_result(pl);
        printf("%5llu | %9.0f m | %8.0f | %9.0f | %8.1f %% | %8d | %5d | %5.0f | %8.0f m3 | %15.0f m3 | %d\n", (unsigned long long)p.seed, r->length,
               r->cut, r->fill, r->max_grade * 100, r->samples, ticks, r->cost, r->missing, r->missing_back, r->tries);

        {   /* what the result really asks for, measured on the terrain across the whole width */
            double on = 0, cut = 0, fill = 0, deep = 0, ch = 0;
            for (int i = 0; i < r->stake_count; i++) { double at; on += sim_road_off(r->stakes[i].x, r->stakes[i].z, &at) < 3; }
            for (int i = 0, k = 0; i + 1 < r->path_count; i++) {      /* every 25 cm along, 16 places across */
                rp_vec2 u = r->path[i], v = r->path[i + 1];
                double l = hypot(v.x - u.x, v.z - u.z);
                int m = (int)(l / 0.25) + 1;
                for (int j = 0; j < m && l > 1e-9; j++) {
                    double t = (j + 0.5) / m, s = ch + l * t, nx = -(v.z - u.z) / l, nz = (v.x - u.x) / l;
                    while (k + 2 < r->stake_count && r->stakes[k + 1].station < s) k++;
                    const rp_stake *q = &r->stakes[k], *w = q + 1;
                    double g = q->grade + (w->grade - q->grade) * (s - q->station) / (w->station - q->station);
                    for (int c = 0; c < 16; c++) {
                        double o = ((c + 0.5) / 16 - 0.5) * p.road_width, d = sim_height(&T, u.x + (v.x - u.x) * t + nx * o, u.z + (v.z - u.z) * t + nz * o) - g;
                        double vol = d * l / m * p.road_width / 16;
                        if (vol > 0) cut += vol; else fill -= vol;
                        if (fabs(o) < 0.2 && fabs(d) > deep) deep = fabs(d);
                    }
                }
                ch += l;
            }
            printf("      | medido na largura toda: corte %.0f m3, aterro %.0f m3 | na estrada antiga: %.0f %% das estacas | mais fundo no eixo %.2f m\n", cut, fill, 100 * on / r->stake_count, deep);
        }

        char path[512];
        /* plan */
        image im = img_new(MAP, MAP);
        memcpy(im.px, base.px, (size_t)MAP * MAP * 3);
        static const int lc[6][3] = { { 255, 255, 0 }, { 0, 220, 255 }, { 255, 120, 255 }, { 120, 255, 120 }, { 255, 160, 0 }, { 0, 0, 255 } };
        for (int sg = 0; sg < rp_route_segments(pl); sg++) {
            const double* s;
            int ns = rp_samples(rp_route_segment(pl, sg), &s);
            for (int i = 0; i < ns; i++) {
                int lv = (int)s[i * 4 + 3];
                if (lv < 0) continue;
                const int* c = lc[lv % 6];
                img_dot(&im, (int)s[i * 4], (int)s[i * 4 + 1], lv == 0 ? 2 : 1, c[0], c[1], c[2]);
            }
        }
        for (int gi = 0; gi < ng; gi++) {   /* guides: via black ring, prefer green circle, avoid red circle */
            const rp_guide* g = &guides[gi];
            int cr = g->kind == RP_GUIDE_AVOID ? 220 : 0, cg = g->kind == RP_GUIDE_PREFER ? 200 : 0;
            double rad = g->kind == RP_GUIDE_VIA ? 9 : g->radius;
            for (int t = 0; t < 360; t++)
                img_dot(&im, (int)(g->x + rad * cos(t * 0.01745)), (int)(g->z + rad * sin(t * 0.01745)), 1, cr, cg, 0);
        }
        for (int i = 0; i + 1 < r->path_count; i++)
            img_line(&im, r->path[i].x, r->path[i].z, r->path[i + 1].x, r->path[i + 1].z, 2, 230, 30, 30);
        for (int i = 0; i < r->stake_count; i++) img_dot(&im, (int)r->stakes[i].x, (int)r->stakes[i].z, 2, 255, 255, 255);
        img_dot(&im, (int)a.x, (int)a.z, 6, 0, 0, 0);
        img_dot(&im, (int)b.x, (int)b.z, 6, 0, 0, 0);
        snprintf(path, sizeof path, "%s/plan_%llu.bmp", out, (unsigned long long)p.seed);
        if (!img_save(&im, path)) fprintf(stderr, "nao consegui gravar %s (a pasta existe?)\n", path);
        free(im.px);

        /* profile */
        image pr = img_new(1200, 400);
        for (size_t i = 0; i < (size_t)1200 * 400 * 3; i++) pr.px[i] = 245;
        double lo = 1e9, hi = -1e9;
        for (int i = 0; i < r->stake_count; i++) {
            double t = r->stakes[i].terrain, g = r->stakes[i].grade;
            if (t < lo) lo = t; if (g < lo) lo = g; if (t > hi) hi = t; if (g > hi) hi = g;
        }
        double span = hi - lo < 1 ? 1 : hi - lo;
        for (int i = 0; i + 1 < r->stake_count; i++) {
            const rp_stake *s0 = &r->stakes[i], *s1 = &r->stakes[i + 1];
            double x0 = 20 + s0->station / r->length * 1160, x1 = 20 + s1->station / r->length * 1160;
            double t0 = 380 - (s0->terrain - lo) / span * 340, t1 = 380 - (s1->terrain - lo) / span * 340;
            double g0 = 380 - (s0->grade - lo) / span * 340, g1 = 380 - (s1->grade - lo) / span * 340;
            img_line(&pr, x0, t0, x1, t1, 1, 130, 90, 40);
            img_line(&pr, x0, g0, x1, g1, 1, 220, 30, 30);
        }
        snprintf(path, sizeof path, "%s/profile_%llu.bmp", out, (unsigned long long)p.seed);
        img_save(&pr, path);
        free(pr.px);

        /* stakes */
        snprintf(path, sizeof path, "%s/stakes_%llu.csv", out, (unsigned long long)p.seed);
        FILE* f = fopen(path, "w");
        if (f) {
            fprintf(f, "estaca,station_m,x,z,terreno,greide,delta,sobra_m3\n");
            for (int i = 0; i < r->stake_count; i++) {
                const rp_stake* k = &r->stakes[i];
                fprintf(f, "E%d,%.1f,%.2f,%.2f,%.2f,%.2f,%.2f,%.0f\n", i, k->station, k->x, k->z, k->terrain, k->grade, k->delta, k->spare);
            }
            fclose(f);
        }
        if (alt == 0) {
            printf("  niveis:");
            for (int l = 0; l < r->levels; l++) printf("  %.0fm:%d nos", r->level[l].cell, r->level[l].nodes);
            printf("\n");
        }
        rp_route_destroy(pl);
    }
    free(base.px);
    return 0;
}
