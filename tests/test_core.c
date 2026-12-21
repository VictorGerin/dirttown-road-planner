/* test_core.c - checks of the planner core. Prints each check; exit code = failures. */
#include "rp.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>

static int fails = 0;
#define CHECK(cond, ...) do { if (cond) printf("ok    "); else { printf("FALHA "); fails++; } printf(__VA_ARGS__); printf("\n"); } while (0)

typedef double (*hfn)(double x, double z);
static double flat(double x, double z) { (void)x; (void)z; return 50; }
/* a wall across the straight line, with a gap far to one side */
static double wall(double x, double z) {
    if (x > 240 && x < 260 && !(z > 400 && z < 460)) return 90;
    return 50;
}

/* 4 m up over a hollow and then a hill, or the hill first: the same ground seen from each end */
static double hollow_hill(double x, double z) { (void)z; return 50 - 4 * exp(-pow((x - 150) / 35, 2)) + 6 * exp(-pow((x - 350) / 35, 2)); }
static double hump(double x, double z) { (void)z; return 50 + 5 * exp(-pow((x - 240) / 15, 2)); }
static double hill_hollow(double x, double z) { return hollow_hill(500 - x, z); }
/* a deep hollow on the straight line; past z = 130 the ground is flat */
static double slope6(double x, double z) { (void)z; return 50 + 0.06 * x; }
static double pit(double x, double z) { double d = hypot(x - 250, z); return 50 - 14 * exp(-d * d / (60 * 60)); }

static rp_planner* run(const rp_params* p, rp_vec2 a, rp_vec2 b, hfn h) {
    rp_planner* pl = rp_create(p, a, b);
    rp_request req[512];
    int guard = 0;
    while ((rp_status_of(pl) == RP_SAMPLING || rp_status_of(pl) == RP_READY) && guard++ < 100000) {
        int n = rp_requests(pl, req, 512);
        for (int i = 0; i < n; i++) rp_supply(pl, req[i].id, h(req[i].x, req[i].z), 1.0);
        rp_step(pl);
    }
    return pl;
}

static rp_route* run_route(const rp_params* p, rp_vec2 a, rp_vec2 b, const rp_guide* g, int ng, hfn h) {
    rp_route* r = rp_route_create(p, a, b, g, ng);
    rp_request req[512];
    int guard = 0;
    while ((rp_route_status(r) == RP_SAMPLING || rp_route_status(r) == RP_READY) && guard++ < 100000) {
        int n = rp_route_requests(r, req, 512);
        for (int i = 0; i < n; i++) rp_route_supply(r, req[i].id, h(req[i].x, req[i].z), 1.0);
        rp_route_step(r);
    }
    return r;
}

int main(void) {
    rp_params p;
    rp_params_default(&p);
    rp_vec2 a = { 0, 0 }, b = { 500, 100 };

    /* 1. flat ground: almost straight, no earthwork */
    rp_planner* pl = run(&p, a, b, flat);
    CHECK(rp_status_of(pl) == RP_DONE, "plano: terminou (%s)", rp_status_text(pl));
    const rp_result* r = rp_get_result(pl);
    double straight = hypot(500, 100);
    CHECK(r->length < straight * 1.08, "plano: comprimento %.1f perto da reta %.1f", r->length, straight);
    CHECK(r->cut + r->fill < 1.0, "plano: sem terraplenagem (%.2f m3)", r->cut + r->fill);
    CHECK(r->stake_count >= (int)(straight / p.station_spacing), "plano: %d estacas", r->stake_count);
    CHECK(fabs(r->stakes[0].x - a.x) < 1e-6 && fabs(r->stakes[r->stake_count - 1].x - b.x) < 1e-6, "plano: estacas comecam em A e terminam em B");
    double len1 = r->length;
    rp_destroy(pl);

    /* 2. same seed -> same result; other seed -> different samples */
    pl = run(&p, a, b, flat);
    CHECK(fabs(rp_get_result(pl)->length - len1) < 1e-9, "semente igual: mesmo resultado");
    rp_destroy(pl);
    p.seed = 99;
    pl = run(&p, a, b, flat);
    CHECK(fabs(rp_get_result(pl)->length - len1) > 1e-9, "outra semente: resultado diferente (%.3f vs %.3f)", rp_get_result(pl)->length, len1);
    rp_destroy(pl);
    p.seed = 1;

    /* 3. a wall: the shortest-road setting climbs it (earthwork), the least-earthwork setting goes round */
    rp_vec2 a2 = { 50, 200 }, b2 = { 450, 200 };
    rp_params_balance(&p, 0.0);
    pl = run(&p, a2, b2, wall);
    double earth_short = rp_get_result(pl)->cut + rp_get_result(pl)->fill, len_short = rp_get_result(pl)->length;
    rp_destroy(pl);
    rp_params_balance(&p, 1.0);
    p.margin = 0.8;
    pl = run(&p, a2, b2, wall);
    double earth_round = rp_get_result(pl)->cut + rp_get_result(pl)->fill, len_round = rp_get_result(pl)->length;
    CHECK(rp_status_of(pl) == RP_DONE, "muro: terminou");
    rp_destroy(pl);
    CHECK(len_round > len_short && earth_round < earth_short,
          "muro: curto %.0f m / %.0f m3, contorno %.0f m / %.0f m3", len_short, earth_short, len_round, earth_round);

    /* 4. grade DP keeps the max rise and the ends */
    double t[50], g[50];
    for (int i = 0; i < 50; i++) t[i] = 100 + 8 * sin(i / 4.0) + (i == 25 ? 15 : 0);
    CHECK(rp_fit_grade(t, 50, 1.0, 0.05, g), "greide: resolveu");
    double worst = 0;
    for (int i = 1; i < 50; i++) worst = fmax(worst, fabs(g[i] - g[i - 1]));
    CHECK(worst <= 1.0 + 1e-9, "greide: subida max por estaca %.3f <= 1.0", worst);
    CHECK(fabs(g[0] - t[0]) <= 0.05 && fabs(g[49] - t[49]) <= 0.05, "greide: pontas no terreno");
    CHECK(fabs(g[25] - t[25]) > 5, "greide: corta o pico isolado (delta %.1f)", g[25] - t[25]);

    /* 5. guides: via, avoid (forbidden), prefer */
    {
        rp_params q; rp_params_default(&q);
        rp_vec2 A = { 0, 0 }, B = { 600, 0 };
        rp_guide via = { RP_GUIDE_VIA, 300, 150, 0, 0 };
        rp_route* rt = run_route(&q, A, B, &via, 1, flat);
        CHECK(rp_route_status(rt) == RP_DONE, "via: terminou (%s)", rp_route_text(rt));
        const rp_result* rr = rp_route_result(rt);
        double best = 1e9;
        for (int i = 0; i < rr->path_count; i++) best = fmin(best, hypot(rr->path[i].x - 300, rr->path[i].z - 150));
        CHECK(best < 1e-6, "via: passa exatamente pelo ponto (%.3f m)", best);
        int mono = 1;
        for (int i = 1; i < rr->stake_count; i++) if (rr->stakes[i].station <= rr->stakes[i - 1].station) mono = 0;
        CHECK(mono && fabs(rr->stakes[rr->stake_count - 1].x - B.x) < 1e-6, "via: estacas em ordem ate B (%d)", rr->stake_count);
        rp_route_destroy(rt);

        rp_guide avoid = { RP_GUIDE_AVOID, 300, 0, 80, 0 };
        rt = run_route(&q, A, B, &avoid, 1, flat);
        rr = rp_route_result(rt);
        best = 1e9;
        for (int i = 0; i < rr->path_count; i++) best = fmin(best, hypot(rr->path[i].x - 300, rr->path[i].z));
        CHECK(rp_route_status(rt) == RP_DONE && best >= 80 - 1e-6, "evitar: fica fora do circulo (mais perto %.1f m >= 80)", best);
        rp_route_destroy(rt);

        rp_guide pref = { RP_GUIDE_PREFER, 300, 120, 90, 0.8 };
        rt = run_route(&q, A, B, &pref, 1, flat);
        rr = rp_route_result(rt);
        best = 1e9;
        for (int i = 0; i < rr->path_count; i++) best = fmin(best, hypot(rr->path[i].x - 300, rr->path[i].z - 120));
        CHECK(rp_route_status(rt) == RP_DONE && best < 60, "preferir: puxa a estrada para o ponto (%.1f m do centro)", best);
        rp_route_destroy(rt);

        /* determinism of the whole route */
        rp_guide two[2] = { { RP_GUIDE_VIA, 300, 150, 0, 0 }, { RP_GUIDE_PREFER, 450, -60, 70, 0.6 } };
        q.seed = 1234;
        rp_route* r1 = run_route(&q, A, B, two, 2, wall);
        rp_route* r2 = run_route(&q, A, B, two, 2, wall);
        const rp_result *x1 = rp_route_result(r1), *x2 = rp_route_result(r2);
        int same = x1->stake_count == x2->stake_count && x1->path_count == x2->path_count;
        for (int i = 0; same && i < x1->stake_count; i++) same = x1->stakes[i].x == x2->stakes[i].x && x1->stakes[i].grade == x2->stakes[i].grade;
        CHECK(same, "semente 1234: rota identica nas duas execucoes");
        rp_route_destroy(r1); rp_route_destroy(r2);
    }

    /* 6. the dirt goes from the start to the end */
    {
        rp_params q; rp_params_default(&q);
        rp_vec2 A = { 0, 0 }, B = { 500, 0 };
        q.margin = 0.05; q.cell_coarse = 16;
        q.grade_max = 0.06; q.grade_ideal = 0.04;
        q.depth_max = 0;                           /* this rule alone; the limit on depth has its own check below */
        q.w_haul = 0;
        rp_route* off = run_route(&q, A, B, NULL, 0, hollow_hill);
        q.w_haul = 1;
        rp_route* on = run_route(&q, A, B, NULL, 0, hollow_hill);
        const rp_result *r0 = rp_route_result(off), *r1 = rp_route_result(on);
        CHECK(rp_route_status(on) == RP_DONE && r0->missing > 50 && r1->missing < 0.35 * r0->missing,
              "terra: buraco antes do morro, faltavam %.0f m3 e agora %.0f m3 (corte %.0f->%.0f, aterro %.0f->%.0f)", r0->missing, r1->missing, r0->cut, r1->cut, r0->fill, r1->fill);
        CHECK(r1->max_grade <= q.grade_max + 1e-6 || r1->max_grade <= r0->max_grade + 1e-6, "terra: respeita a rampa maxima (%.1f %%)", r1->max_grade * 100);
        double sp = 0, worst_sp = 0;
        for (int i = 0; i < r1->stake_count; i++) worst_sp = fmin(worst_sp, sp = r1->stakes[i].spare);
        CHECK(fabs(-worst_sp - r1->missing) < 1e-6 && fabs(sp - (r1->cut - r1->fill)) < 1e-6, "terra: a sobra por estaca fecha com os totais");
        rp_route_destroy(off); rp_route_destroy(on);

        rp_route* good = run_route(&q, A, B, NULL, 0, hill_hollow);
        const rp_result* r2 = rp_route_result(good);
        /* the ramp at the foot of the hill needs a little dirt before the first cut: a blade or two, not none */
        CHECK(r2->missing < 20, "terra: morro antes do buraco, quase nada falta (%.0f m3)", r2->missing);
        rp_route_destroy(good);

        /* 7. depth: a narrow hump, with the limit off (one trench) and on (a little cut, a little fill) */
        double deep[2] = { 0, 0 };
        for (int on_ = 0; on_ < 2; on_++) {
            q.depth_max = on_ ? 0.5 : 0;
            rp_route* rd = run_route(&q, A, B, NULL, 0, hump);
            const rp_result* x = rp_route_result(rd);
            for (int i = 0; i < x->stake_count; i++) deep[on_] = fmax(deep[on_], fabs(x->stakes[i].delta));
            CHECK(x->max_grade <= q.grade_max + 1e-6, "fundo: respeita a rampa maxima (%.1f %%)", x->max_grade * 100);
            rp_route_destroy(rd);
        }
        CHECK(deep[1] < 0.8 * deep[0], "fundo: corte ou aterro mais fundo de %.2f m para %.2f m", deep[0], deep[1]);

        rp_params_default(&q);
        rp_params_balance(&q, 0.5);
        off = NULL;
        q.w_haul = 0; off = run_route(&q, A, B, NULL, 0, pit);
        q.w_haul = 1; on = run_route(&q, A, B, NULL, 0, pit);
        r0 = rp_route_result(off); r1 = rp_route_result(on);
        CHECK(r1->missing <= r0->missing + 1, "terra: buraco fundo, %.0f m3 (%.0f m) -> %.0f m3 (%.0f m), %d caminhos", r0->missing, r0->length, r1->missing, r1->length, r1->tries);
        rp_route_destroy(off); rp_route_destroy(on);

        rp_guide via = { RP_GUIDE_VIA, 250, 40, 0, 0 };
        rp_params_default(&q);
        on = run_route(&q, A, B, &via, 1, hollow_hill);
        r1 = rp_route_result(on);
        double off_via = 1e9;
        for (int i = 0; i < r1->stake_count; i++) if (hypot(r1->stakes[i].x - 250, r1->stakes[i].z - 40) < 1e-6) off_via = fabs(r1->stakes[i].delta);
        CHECK(off_via < 0.1, "terra: o ponto obrigatorio continua na altura do chao (%.2f m)", off_via);
        rp_route* again = run_route(&q, A, B, &via, 1, hollow_hill);
        const rp_result* r3 = rp_route_result(again);
        int same = r1->stake_count == r3->stake_count;
        for (int i = 0; same && i < r1->stake_count; i++) same = r1->stakes[i].grade == r3->stakes[i].grade && r1->stakes[i].x == r3->stakes[i].x;
        CHECK(same, "terra: mesma semente, mesma estrada");
        rp_route_destroy(on); rp_route_destroy(again);
    }

    /* 8. the ramp limit holds up to the last stake, whatever the length of the road */
    {
        rp_params q; rp_params_default(&q);
        rp_vec2 A = { 0, 0 };
        double worst = 0, gap = 0;
        for (int k = 0; k < 12; k++) {
            rp_vec2 B = { 400 + 1.7 * k, 30 };
            rp_route* r = run_route(&q, A, B, NULL, 0, hollow_hill);
            const rp_result* x = rp_route_result(r);
            worst = fmax(worst, x->max_grade);
            for (int i = 1; i < x->stake_count; i++) gap = fmax(gap, x->stakes[i].station - x->stakes[i - 1].station);
            rp_route_destroy(r);
        }
        CHECK(worst <= q.grade_max + 1e-6 && gap <= q.station_spacing + 1e-6, "rampa: nunca passa da maxima (%.1f %%), estacas a ate %.1f m", worst * 100, gap);
    }

    /* 9. the height of the marks: ends and a via off the ground; one too high to reach is reported */
    {
        rp_vec2 A = { 0, 0 }, B = { 400, 0 };
        rp_guide via = { RP_GUIDE_VIA, 200, 0, 0, 0, 1, 53 };
        for (int rules = 0; rules < 2; rules++) {
            rp_params q; rp_params_default(&q);
            if (!rules) q.w_haul = q.depth_max = 0;
            q.fix_start = q.fix_end = 1; q.h_start = 52; q.h_end = 48.5;
            rp_route* r = run_route(&q, A, B, &via, 1, flat);
            const rp_result* x = rp_route_result(r);
            double mid = 0;
            for (int i = 0; i < x->stake_count; i++) if (hypot(x->stakes[i].x - 200, x->stakes[i].z) < 1e-6) mid = x->stakes[i].grade;
            double ok_ = q.fix_tol + 0.06;
            CHECK(fabs(x->stakes[0].grade - 52) < ok_ && fabs(mid - 53) < ok_ && fabs(x->stakes[x->stake_count - 1].grade - 48.5) < ok_ && x->off_mark < ok_ && x->max_grade <= q.grade_max + 1e-6,
                  "altura: inicio %.2f, passagem %.2f, fim %.2f", x->stakes[0].grade, mid, x->stakes[x->stake_count - 1].grade);
            rp_route_destroy(r);
        }
        rp_params q; rp_params_default(&q);
        q.fix_start = q.fix_end = 1; q.h_start = 53; q.h_end = 47;
        rp_route* down = run_route(&q, A, B, NULL, 0, flat);          /* filled at the start, cut at the end */
        const rp_result* y = rp_route_result(down);
        CHECK(y->missing > 50 && y->missing_back < 0.2 * y->missing, "terra: pelo outro lado faltaria menos (%.0f m3 contra %.0f m3)", y->missing_back, y->missing);
        rp_route_destroy(down);
        q.fix_start = 0; q.h_end = 70;
        rp_vec2 near_b = { 100, 0 };
        rp_route* r = run_route(&q, A, near_b, NULL, 0, flat);
        const rp_result* x = rp_route_result(r);
        CHECK(x->max_grade <= q.grade_max + 1e-6 && x->off_mark > 7 && x->off_mark < 9 && x->off_at == x->stake_count - 1, "altura: alta demais para a rampa, faltam %.2f m", x->off_mark);
        rp_route_destroy(r);
    }

    /* 10. a climb steeper than the max grade: the road looks for a longer way (zig-zag), it does not dig a trench at the end */
    {
        rp_vec2 A = { 0, 0 }, B = { 300, 0 };
        rp_params q; rp_params_default(&q);
        q.grade_max = 0.03; q.grade_ideal = 0.02;
        rp_route* r = run_route(&q, A, B, NULL, 0, slope6);
        const rp_result* x = rp_route_result(r);
        double worst = 0, end = fabs(x->stakes[x->stake_count - 1].grade - x->stakes[x->stake_count - 1].terrain);
        for (int i = 0; i < x->stake_count; i++) worst = fmax(worst, fabs(x->stakes[i].delta));
        CHECK(x->length > 450 && worst < 2.0 && end <= q.fix_tol + 0.06 && fabs(x->stakes[0].delta) <= q.fix_tol + 0.06,
              "subida forte: caminho de %.0f m (reta 300), corte ou aterro de ate %.2f m, fim a %.2f m da altura", x->length, worst, end);
        rp_route_destroy(r);
    }

    printf(fails ? "\n%d falha(s)\n" : "\ntudo certo\n", fails);
    return fails;
}
