/* rp.c - Road Planner core. See include/rp.h and docs/. Plain C11, no dependencies. */
#include "rp.h"

#include <float.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

/* ------------------------------------------------------------------ random */
/* splitmix64: small, fast, good enough for jitter; the seed makes runs repeatable */
static uint64_t rng_next(uint64_t* s) {
    uint64_t z = (*s += 0x9E3779B97F4A7C15ull);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
}
static double rng_unit(uint64_t* s) { return (double)(rng_next(s) >> 11) * (1.0 / 9007199254740992.0); }

/* ------------------------------------------------------------------ growable arrays */
static void* grow(void* p, int* cap, int need, size_t elem) {
    if (need <= *cap) return p;
    int c = *cap ? *cap : 64;
    while (c < need) c *= 2;
    void* q = realloc(p, (size_t)c * elem);
    if (!q) return NULL;
    *cap = c;
    return q;
}

/* ------------------------------------------------------------------ samples + reuse hash */
typedef struct { double x, z, h, level; } sample; /* layout shared with rp_samples() */

typedef struct { int64_t key; int id; } hslot;

/* the ground around a sample: slope along x and z, mean distance to that plane; its probes until it is fitted */
typedef struct { float gx, gz, rough; int first, n; } patch;
typedef struct { int of; float dx, dz; double h; } probe;   /* of: its sample; h: NAN until supplied */
#define PROBE_BIT (1 << 23)                              /* a request id: probe or sample, 8M of each */

/* a step of a path read along its way: between samples u < v. n > 0: its probes, waiting; extra: m2 of earthwork a metre
 * of road width takes to drive over what is there */
typedef struct { int u, v, first, n; double extra; } link;

/* what a step from a node costs whatever the road's height: worked out once per level, a search runs many times */
typedef struct { float len, fixed, own, between, su, sv, soil; int to; } step;   /* to: -1 no step, -2 not worked out yet */

struct rp_planner {
    rp_params p;
    rp_vec2 a, b;
    rp_status st;
    char text[160];
    uint64_t rng, prng;                /* prng: the probes only, so that they do not change the samples' places */

    /* samples */
    sample* s; double* soil; unsigned char* have; int ns, scap, soilcap, havecap;
    patch* pt; int ptcap;              /* one a sample */
    probe* pb; int npb, pbcap, pbase;  /* the open level's probes; ids go on from level to level (pbase) */
    int asked;
    int pending;                       /* asked, not yet supplied */
    int* open; int nopen, opencap, rr; /* open request ids (may hold supplied ones; skipped) */

    /* reuse hash: bucket of hq metres -> one sample */
    hslot* hash; int hcap; int hcount; double hq;

    /* phase */
    int phase;                         /* 0 levels, 1 stations */
    int level; double cell;

    /* current level grid */
    double ox, oz; int gw, gh;
    int* grid_node;                    /* gw*gh, active node index or -1 */
    int* node_sample; int* node_cell; int nnodes;
    int* node_try; int tries;          /* tries sample ids a node: the flattest becomes its sample */
    int start_node, goal_node;

    /* path of the last level searched */
    rp_vec2* path; double* path_relief; int npath;
    /* accepted path the corridor is built around, and its cost */
    rp_vec2* cpath; double* crelief; int ncpath;
    int* path_s; double* path_guess;   /* the searched path: its samples; what each step was charged unread, -1 = it was read */
    link* lk; int nlk, lkcap; int* lkh; int lkhcap;
    step* steps; int* path_st;         /* 16 a node; the searched path's states */
    int checking, rounds; double cand;
    rp_vec2* bpath; double* brelief; int nbpath; double bcost;   /* the best path read so far in this level */
    double prev_cost;
    double corr_mult; int reexpanded;

    /* bounding box of level 0 */
    double bx0, bz0, bx1, bz1;

    /* stations */
    rp_vec2* st_pos; double* st_ch; int* st_sample; int nst;

    rp_result res;

    /* user guides (PREFER / AVOID only) */
    rp_guide* guides; int ng;
    double hscale;                     /* heuristic factor: w_dist * (1 - strongest prefer discount) */
};

static int64_t hkey(double x, double z, double q) {
    int64_t ix = (int64_t)floor(x / q), iz = (int64_t)floor(z / q);
    return (ix * 73856093ll) ^ (iz * 19349663ll) ^ ((ix + 7) << 32);
}

static int hash_find(rp_planner* pl, double x, double z, double maxd) {
    if (!pl->hcap) return -1;
    int64_t k = hkey(x, z, pl->hq);
    unsigned i = (unsigned)((uint64_t)k * 11400714819323198485ull >> 40) & (pl->hcap - 1);
    for (;;) {
        hslot* h = &pl->hash[i];
        if (h->id < 0) return -1;
        if (h->key == k) {
            sample* s = &pl->s[h->id];
            double dx = s->x - x, dz = s->z - z;
            return dx * dx + dz * dz <= maxd * maxd ? h->id : -1;
        }
        i = (i + 1) & (pl->hcap - 1);
    }
}

static void hash_put(rp_planner* pl, int id) {
    if ((pl->hcount + 1) * 2 > pl->hcap) {
        int nc = pl->hcap ? pl->hcap * 2 : 4096;
        hslot* nh = (hslot*)malloc(sizeof(hslot) * (size_t)nc);
        if (!nh) return;
        for (int i = 0; i < nc; i++) nh[i].id = -1;
        hslot* old = pl->hash; int oc = pl->hcap;
        pl->hash = nh; pl->hcap = nc; pl->hcount = 0;
        for (int i = 0; i < oc; i++) if (old[i].id >= 0) hash_put(pl, old[i].id);
        free(old);
    }
    sample* s = &pl->s[id];
    int64_t k = hkey(s->x, s->z, pl->hq);
    unsigned i = (unsigned)((uint64_t)k * 11400714819323198485ull >> 40) & (pl->hcap - 1);
    for (;;) {
        hslot* h = &pl->hash[i];
        if (h->id < 0) { h->key = k; h->id = id; pl->hcount++; return; }
        if (h->key == k) { h->id = id; return; } /* keep the newest in the bucket */
        i = (i + 1) & (pl->hcap - 1);
    }
}

static int ask(rp_planner* pl, int id) {
    int* op = (int*)grow(pl->open, &pl->opencap, pl->nopen + 1, sizeof(int));
    if (!op) return 0;
    pl->open = op; pl->open[pl->nopen++] = id;
    pl->pending++; pl->asked++;
    return 1;
}

/* ------------------------------------------------------------------ the ground around a point */
static double patch_limit(const rp_planner* pl) {
    double edge = 0.5 * pl->p.road_width;
    return pl->p.patch_reach > 0 && !pl->phase ? fmax(edge, 0.5 * pl->cell) : edge;
}

/* ------------------------------------------------------------------ the map's edge */
/* metres a road centred there is too close to the edge (or past it); 0 = fine */
static double edge_over(const rp_params* p, double x, double z) {
    if (!p->has_area) return 0;
    double in = 0.5 * p->road_width + fmax(p->edge_margin, 0);
    double dx = fmax(fmax(p->area_x0 + in - x, x - (p->area_x1 - in)), 0), dz = fmax(fmax(p->area_z0 + in - z, z - (p->area_z1 - in)), 0);
    return hypot(dx, dz);
}

/* moves a point of the cell at (cx, cz) off the edge strip, inside its cell; 0 = no road through this cell. Both what is
 * left of the map and the points no further out than a mark are convex: lines between the points stay in, too */
static int off_edge(const rp_planner* pl, double cx, double cz, double* x, double* z) {
    const rp_params* p = &pl->p;
    double over = edge_over(p, *x, *z);
    if (over <= 0) return 1;
    double in = 0.5 * p->road_width + fmax(p->edge_margin, 0), half = 0.5 * pl->cell;
    double nx = fmin(fmax(*x, p->area_x0 + in), p->area_x1 - in), nz = fmin(fmax(*z, p->area_z0 + in), p->area_z1 - in);
    if (fabs(nx - cx) <= half && fabs(nz - cz) <= half && edge_over(p, nx, nz) <= 0) { *x = nx; *z = nz; return 1; }
    const rp_vec2 mark[2] = { pl->a, pl->b };
    for (int i = 0; i < 2; i++) {                             /* the way in from a mark in the strip */
        double out = edge_over(p, mark[i].x, mark[i].z);
        if (over <= out && hypot(*x - mark[i].x, *z - mark[i].z) <= 1.5 * out + 3 * pl->cell) return 1;
    }
    return 0;
}

/* asks for heights around sample id: x and z each from a normal distribution, drawn again outside the limit */
static int add_probes(rp_planner* pl, int id) {
    int n = (int)(pl->p.patch_points + 0.5);
    if (n <= 0) return 1;
    n = n < 3 ? 3 : n > 256 ? 256 : n;
    if (pl->pbase + pl->npb + n >= PROBE_BIT) return 1;   /* out of ids: this point goes by its height alone */
    probe* pb = (probe*)grow(pl->pb, &pl->pbcap, pl->npb + n, sizeof(probe));
    if (!pb) return 0;
    pl->pb = pb;
    double lim = patch_limit(pl), sd = lim * fmin(fmax(pl->p.patch_spread, 0.05), 5.0);
    pl->pt[id].first = pl->npb; pl->pt[id].n = n;
    for (int i = 0; i < n; i++) {
        double dx, dz;
        do {                                              /* Box-Muller: two independent normals */
            double r = sd * sqrt(-2 * log(1 - rng_unit(&pl->prng))), a = 2 * M_PI * rng_unit(&pl->prng);
            dx = r * cos(a); dz = r * sin(a);
        } while (dx * dx + dz * dz > lim * lim);
        if (pl->p.has_area) {                             /* past the map's edge there is no ground to read */
            double x = pl->s[id].x, z = pl->s[id].z;
            if (x >= pl->p.area_x0 && x < pl->p.area_x1) dx = fmin(fmax(dx, pl->p.area_x0 - x), pl->p.area_x1 - 0.01 - x);
            if (z >= pl->p.area_z0 && z < pl->p.area_z1) dz = fmin(fmax(dz, pl->p.area_z0 - z), pl->p.area_z1 - 0.01 - z);
        }
        probe* q = &pl->pb[pl->npb];
        q->of = id; q->dx = (float)dx; q->dz = (float)dz; q->h = NAN;
        if (!ask(pl, PROBE_BIT | (pl->pbase + pl->npb))) return 0;
        pl->npb++;
    }
    return 1;
}

/* every height is in: a plane through each new point's probes (least squares, the point itself among them) */
static void fit_patches(rp_planner* pl) {
    for (int id = 0; pl->npb && id < pl->ns; id++) {
        patch* t = &pl->pt[id];
        if (!t->n) continue;
        const probe* q = pl->pb + t->first;
        double h0 = pl->s[id].h, m = t->n + 1, sx = 0, sz = 0, sh = 0, xx = 0, zz = 0, xz = 0, xh = 0, zh = 0;
        for (int i = 0; i < t->n; i++) { sx += q[i].dx; sz += q[i].dz; sh += q[i].h - h0; }
        sx /= m; sz /= m; sh /= m;
        for (int i = -1; i < t->n; i++) {
            double x = (i < 0 ? 0 : q[i].dx) - sx, z = (i < 0 ? 0 : q[i].dz) - sz, h = (i < 0 ? 0 : q[i].h - h0) - sh;
            xx += x * x; zz += z * z; xz += x * z; xh += x * h; zh += z * h;
        }
        double keep = 1e-3 * (xx + zz) + 1e-9;            /* points almost in line say little across it */
        xx += keep; zz += keep;
        double det = xx * zz - xz * xz, gx = (xh * zz - zh * xz) / det, gz = (zh * xx - xh * xz) / det, off = fabs(sh - gx * sx - gz * sz);
        for (int i = 0; i < t->n; i++) off += fabs(q[i].h - h0 - sh - gx * (q[i].dx - sx) - gz * (q[i].dz - sz));
        t->gx = (float)gx; t->gz = (float)gz; t->rough = (float)(off / m);
        t->n = 0;
    }
    pl->pbase += pl->npb; pl->npb = 0;
}

/* slope of the ground across a road that runs along (dx, dz) */
static double side_slope(const patch* t, double dx, double dz) {
    double l = hypot(dx, dz);
    return l > 1e-9 ? fabs(t->gx * dz - t->gz * dx) / l : 0;
}

/* m2 of cut + fill, on top of width * |d|, to make a road flat across its width on ground with that slope: the
 * uphill side is cut and the downhill side filled. d: the road's middle off the ground */
static double side_area(double slope, double width, double d) {
    double half = 0.5 * width - (slope > 1e-9 ? fabs(d) / slope : 0);
    return slope > 1e-9 && half > 0 ? slope * half * half : 0;
}

/* ------------------------------------------------------------------ the ground between two points */
static unsigned link_slot(const rp_planner* pl, int u, int v) {
    unsigned i = (unsigned)((((uint64_t)u << 32 | (unsigned)v) * 11400714819323198485ull) >> 40) & (pl->lkhcap - 1);
    while (pl->lkh[i] >= 0 && (pl->lk[pl->lkh[i]].u != u || pl->lk[pl->lkh[i]].v != v)) i = (i + 1) & (pl->lkhcap - 1);
    return i;
}
static const link* find_link(const rp_planner* pl, int u, int v) {
    if (!pl->nlk) return NULL;
    int k = pl->lkh[u < v ? link_slot(pl, u, v) : link_slot(pl, v, u)];
    return k < 0 ? NULL : &pl->lk[k];
}
static void clear_links(rp_planner* pl) {
    pl->nlk = pl->checking = pl->rounds = 0; pl->bcost = DBL_MAX;
    for (int i = 0; i < pl->lkhcap; i++) pl->lkh[i] = -1;
}

/* asks for n heights between two places, from (x, z) on: one at random in each nth, so that no regular bumps hide */
static int add_line(rp_planner* pl, int of, double x, double z, double tx, double tz, int n) {
    if (pl->pbase + pl->npb + n >= PROBE_BIT) return 0;
    probe* pb = (probe*)grow(pl->pb, &pl->pbcap, pl->npb + n, sizeof(probe));
    if (!pb) return 0;
    pl->pb = pb;
    for (int k = 0; k < n; k++) {
        double t = (k + 0.2 + 0.6 * rng_unit(&pl->prng)) / n;
        probe* q = &pl->pb[pl->npb];
        q->of = of; q->h = NAN;
        q->dx = (float)(x + (tx - x) * t - pl->s[of].x); q->dz = (float)(z + (tz - z) * t - pl->s[of].z);
        if (!ask(pl, PROBE_BIT | (pl->pbase + pl->npb))) return 0;
        pl->npb++;
    }
    return 1;
}

/* asks for the ground along the steps of the path not read yet; returns how many steps */
static int read_path(rp_planner* pl) {
    int fresh = 0;
    for (int i = 0; i + 1 < pl->npath; i++) {
        int u = pl->path_s[i], v = pl->path_s[i + 1];
        if (u > v) { int t = u; u = v; v = t; }
        if (u == v || find_link(pl, u, v)) continue;
        if ((pl->nlk + 1) * 2 > pl->lkhcap) {
            int nc = pl->lkhcap ? 2 * pl->lkhcap : 1024;
            int* h = (int*)malloc(sizeof(int) * (size_t)nc);
            if (!h) return fresh;
            free(pl->lkh); pl->lkh = h; pl->lkhcap = nc;
            for (int k = 0; k < nc; k++) h[k] = -1;
            for (int k = 0; k < pl->nlk; k++) h[link_slot(pl, pl->lk[k].u, pl->lk[k].v)] = k;
        }
        link* lk = (link*)grow(pl->lk, &pl->lkcap, pl->nlk + 1, sizeof(link));
        if (!lk) return fresh;
        pl->lk = lk;
        const sample *a = &pl->s[u], *b = &pl->s[v];
        int n = (int)fmin(fmax(hypot(b->x - a->x, b->z - a->z) / pl->p.check_step + 0.5, 1), 300);
        link l = { u, v, pl->npb, n, 0 };
        if (!add_line(pl, u, a->x, a->z, b->x, b->z, n)) return fresh;
        pl->lkh[link_slot(pl, u, v)] = pl->nlk;
        pl->lk[pl->nlk++] = l;
        fresh++;
    }
    return fresh;
}

static double depth_cost(double d, double limit);
static int fit_grade(const double* t, int n, double max_rise, const double* gap, double step, double limit, double tol, const double* w,
                     const double* lin, const double* fix, double* grade);

/* the heights along the steps are in: the least earthwork that makes each passable. A road follows the ground up to the
 * max grade, so a smooth hill costs nothing here; a step steeper than that from end to end is paid in edge_cost */
static void weigh_links(rp_planner* pl) {
    for (int k = 0; k < pl->nlk; k++) {
        link* l = &pl->lk[k];
        if (!l->n) continue;
        const sample *a = &pl->s[l->u], *b = &pl->s[l->v];
        double len = hypot(b->x - a->x, b->z - a->z), rise = b->h - a->h, most = pl->p.grade_max * len;
        double tilt = rise > most ? rise - most : rise < -most ? rise + most : 0;
        double at[302], t[302], gap[302], w[302], g[302];
        int n = l->n + 2;
        for (int i = 0; i < n; i++) {
            const probe* q = i && i + 1 < n ? &pl->pb[l->first + i - 1] : NULL;
            at[i] = q ? hypot(q->dx, q->dz) : i ? len : 0;
            t[i] = (q ? q->h : i ? b->h : a->h) - tilt * at[i] / len;
        }
        for (int i = 0; i < n; i++) {
            gap[i] = i + 1 < n ? at[i + 1] - at[i] : 0;
            w[i] = 0.5 * (gap[i] + (i ? at[i] - at[i - 1] : 0));
        }
        double step = fmin(pl->p.grade_step > 0 ? pl->p.grade_step : 0.05, 0.1 * pl->p.grade_max * len / (n - 1));
        if (fit_grade(t, n, pl->p.grade_max, gap, step, pl->p.depth_max, 0, w, NULL, NULL, g))
            for (int i = 0; i < n; i++) l->extra += w[i] * depth_cost(g[i] - t[i], pl->p.depth_max);
        l->n = 0;
    }
}

/* a sample at (x, z): reuse one within reuse metres, else a new open request */
static int sample_at(rp_planner* pl, double x, double z, double reuse) {
    if (reuse > 0) {
        int id = hash_find(pl, x, z, reuse);
        if (id >= 0) return id;
    }
    int n = pl->ns + 1;
    sample* s = (sample*)grow(pl->s, &pl->scap, n, sizeof(sample));
    if (!s) return -1;
    pl->s = s;
    int c1 = pl->soilcap, c2 = pl->havecap;
    double* so = (double*)grow(pl->soil, &c1, n, sizeof(double));
    if (!so) return -1;
    pl->soil = so; pl->soilcap = c1;
    unsigned char* hv = (unsigned char*)grow(pl->have, &c2, n, 1);
    if (!hv) return -1;
    pl->have = hv; pl->havecap = c2;
    patch* pt = (patch*)grow(pl->pt, &pl->ptcap, n, sizeof(patch));
    if (!pt) return -1;
    pl->pt = pt;
    if (n >= PROBE_BIT) return -1;
    int id = pl->ns++;
    pl->s[id].x = x; pl->s[id].z = z; pl->s[id].h = 0; pl->s[id].level = pl->phase ? -1 : pl->level;
    pl->soil[id] = 1.0; pl->have[id] = 0;
    memset(&pl->pt[id], 0, sizeof(patch));
    if (!ask(pl, id) || !add_probes(pl, id)) return -1;
    hash_put(pl, id);
    return id;
}

/* ------------------------------------------------------------------ params */
void rp_params_default(rp_params* p) {
    memset(p, 0, sizeof *p);
    p->w_dist = 1.0;
    p->w_earth = 1.0;
    p->w_grade = 4.0;
    p->w_curve = 1.5;
    p->w_soil = 0.5;
    p->w_haul = 1.0;
    p->grade_ideal = 0.09;
    p->grade_max = 0.12;
    p->depth_max = 0.5;
    p->road_width = 6.0;
    p->min_radius = 15.0;
    p->spline_tol = 0.5;
    p->cell_coarse = 32.0;
    p->cell_fine = 4.0;
    p->corridor = 2.5;
    p->margin = 0.35;
    p->jitter = 0.8;
    p->relief_widen = 4.0;
    p->stop_rel = 0.0;   /* off: always refine down to cell_fine */
    p->reexpand = 0.25;
    p->max_reexpand = 4;
    p->patch_points = 16;
    p->patch_reach = 0;
    p->patch_spread = 0.5;
    p->spot_tries = 4;
    p->edge_margin = 5;
    p->check_step = 1;
    p->ground_step = 0.25;
    p->check_rounds = 10;
    p->station_spacing = 20.0;
    p->grade_step = 0.05;
    p->fix_tol = 0.1;
    p->seed = 1;
}

void rp_params_balance(rp_params* p, double balance) {
    if (balance < 0) balance = 0;
    if (balance > 1) balance = 1;
    p->w_dist = 0.05 + 0.95 * (1.0 - balance); /* never 0: keeps A* fast and paths short */
    p->w_earth = 3.0 * balance;
}

/* ------------------------------------------------------------------ levels */
static void free_level(rp_planner* pl) {
    free(pl->grid_node); pl->grid_node = NULL;
    free(pl->node_sample); pl->node_sample = NULL;
    free(pl->node_cell); pl->node_cell = NULL;
    free(pl->node_try); pl->node_try = NULL;
    free(pl->steps); pl->steps = NULL;
    pl->nnodes = 0;
}

static void set_text(rp_planner* pl) {
    if (pl->st == RP_DONE)
        snprintf(pl->text, sizeof pl->text, "pronto: %.0f m, corte %.0f m3, aterro %.0f m3",
                 pl->res.length, pl->res.cut, pl->res.fill);
    else if (pl->st == RP_FAILED)
        snprintf(pl->text, sizeof pl->text, "%s", pl->text[0] ? pl->text : "falhou");
    else if (pl->phase == 0)
        snprintf(pl->text, sizeof pl->text, "nivel %d (%.0f m): faltam %d amostras", pl->level, pl->cell, pl->pending);
    else
        snprintf(pl->text, sizeof pl->text, "estacas: faltam %d alturas", pl->pending);
}

/* corridor test radius for a grid cell centre: is it close to the previous path? */
static void build_level(rp_planner* pl) {
    free_level(pl);
    clear_links(pl);
    double cell = pl->cell;
    double phx = rng_unit(&pl->rng) * cell, phz = rng_unit(&pl->rng) * cell; /* random grid phase */
    pl->ox = pl->bx0 - phx;
    pl->oz = pl->bz0 - phz;
    pl->gw = (int)ceil((pl->bx1 - pl->ox) / cell) + 1;
    pl->gh = (int)ceil((pl->bz1 - pl->oz) / cell) + 1;
    size_t ncell = (size_t)pl->gw * pl->gh;
    unsigned char* active = (unsigned char*)calloc(ncell, 1);
    pl->grid_node = (int*)malloc(ncell * sizeof(int));
    if (!active || !pl->grid_node) { free(active); pl->st = RP_FAILED; snprintf(pl->text, sizeof pl->text, "sem memoria"); return; }
    for (size_t i = 0; i < ncell; i++) pl->grid_node[i] = -1;

    if (pl->level == 0 || pl->ncpath < 2) {
        memset(active, 1, ncell);
    } else {
        /* stamp the corridor around the previous path, wider where the relief is rough */
        double prev_cell = cell * 2.0;
        for (int i = 0; i + 1 < pl->ncpath; i++) {
            rp_vec2 p0 = pl->cpath[i], p1 = pl->cpath[i + 1];
            double len = hypot(p1.x - p0.x, p1.z - p0.z);
            int steps = (int)ceil(len / (cell * 0.5)) + 1;
            for (int k = 0; k <= steps; k++) {
                double t = (double)k / steps;
                double x = p0.x + (p1.x - p0.x) * t, z = p0.z + (p1.z - p0.z) * t;
                double rel = pl->crelief[i] * (1 - t) + pl->crelief[i + 1] * t;
                double widen = pl->p.relief_widen > 0 ? fmin(1.0, rel / pl->p.relief_widen) : 0.0;
                double r = pl->p.corridor * prev_cell * (1.0 + widen) * pl->corr_mult;
                int gx0 = (int)floor((x - r - pl->ox) / cell), gx1 = (int)floor((x + r - pl->ox) / cell);
                int gz0 = (int)floor((z - r - pl->oz) / cell), gz1 = (int)floor((z + r - pl->oz) / cell);
                for (int gz = gz0; gz <= gz1; gz++) {
                    if (gz < 0 || gz >= pl->gh) continue;
                    for (int gx = gx0; gx <= gx1; gx++) {
                        if (gx < 0 || gx >= pl->gw) continue;
                        double cx = pl->ox + (gx + 0.5) * cell, cz = pl->oz + (gz + 0.5) * cell;
                        if ((cx - x) * (cx - x) + (cz - z) * (cz - z) <= r * r) active[(size_t)gz * pl->gw + gx] = 1;
                    }
                }
            }
        }
    }

    int sgx = (int)floor((pl->a.x - pl->ox) / cell), sgz = (int)floor((pl->a.z - pl->oz) / cell);
    int egx = (int)floor((pl->b.x - pl->ox) / cell), egz = (int)floor((pl->b.z - pl->oz) / cell);
    size_t scell = (size_t)sgz * pl->gw + sgx, ecell = (size_t)egz * pl->gw + egx;
    active[scell] = 1; active[ecell] = 1;

    int count = 0;
    for (size_t i = 0; i < ncell; i++) count += active[i];
    pl->node_sample = (int*)malloc(sizeof(int) * (size_t)count);
    pl->node_cell = (int*)malloc(sizeof(int) * (size_t)count);
    /* a cell much wider than the road: a road in it is easily missed by one point */
    pl->tries = pl->p.patch_points > 0 && cell > 2 * pl->p.road_width ? (int)fmin(fmax(pl->p.spot_tries, 1), 64) : 1;
    pl->node_try = (int*)malloc(sizeof(int) * (size_t)count * (size_t)pl->tries);
    if (!pl->node_sample || !pl->node_cell || !pl->node_try) { free(active); pl->st = RP_FAILED; snprintf(pl->text, sizeof pl->text, "sem memoria"); return; }

    double j = pl->p.jitter;
    double reuse = cell * 0.25; /* an older sample this close stands in for the new one */
    if (pl->p.patch_points > 0 && pl->p.patch_reach > 0) reuse = 0.01;   /* it looked further around */
    pl->nnodes = 0;
    pl->start_node = pl->goal_node = -1;
    for (int gz = 0; gz < pl->gh; gz++)
        for (int gx = 0; gx < pl->gw; gx++) {
            size_t c = (size_t)gz * pl->gw + gx;
            if (!active[c]) continue;
            double x, z;
            int n = pl->nnodes;
            if (c == scell) { x = pl->a.x; z = pl->a.z; pl->start_node = n; }
            else if (c == ecell) { x = pl->b.x; z = pl->b.z; pl->goal_node = n; }
            else {
                x = pl->ox + (gx + 0.5 + j * (rng_unit(&pl->rng) - 0.5)) * cell;
                z = pl->oz + (gz + 0.5 + j * (rng_unit(&pl->rng) - 0.5)) * cell;
            }
            double ccx = pl->ox + (gx + 0.5) * cell, ccz = pl->oz + (gz + 0.5) * cell;
            if (c != scell && c != ecell && !off_edge(pl, ccx, ccz, &x, &z)) continue;
            int sid = sample_at(pl, x, z, (c == scell || c == ecell) ? 0.01 : reuse);
            if (sid < 0) { free(active); pl->st = RP_FAILED; snprintf(pl->text, sizeof pl->text, "sem memoria"); return; }
            pl->node_sample[n] = sid;
            for (int k = 0; k < pl->tries; k++) {
                int other = sid;
                if (k && c != scell && c != ecell) {
                    double ox = pl->ox + (gx + 0.5 + j * (rng_unit(&pl->prng) - 0.5)) * cell;
                    double oz = pl->oz + (gz + 0.5 + j * (rng_unit(&pl->prng) - 0.5)) * cell;
                    if (off_edge(pl, ccx, ccz, &ox, &oz)) other = sample_at(pl, ox, oz, reuse);
                    if (other < 0) { free(active); pl->st = RP_FAILED; snprintf(pl->text, sizeof pl->text, "sem memoria"); return; }
                }
                pl->node_try[(size_t)n * pl->tries + k] = other;
            }
            pl->node_cell[n] = (int)c;
            pl->grid_node[c] = n;
            pl->nnodes++;
        }
    free(active);
    pl->st = pl->pending ? RP_SAMPLING : RP_READY;
}

/* the heights are in: each node goes to the flattest of the places tried in its cell */
static void choose_spots(rp_planner* pl) {
    for (int n = 0; pl->tries > 1 && n < pl->nnodes; n++) {
        double best = DBL_MAX;
        for (int k = 0; k < pl->tries; k++) {
            int id = pl->node_try[(size_t)n * pl->tries + k];
            const patch* t = &pl->pt[id];
            double work = pl->soil[id] * (side_area(hypot(t->gx, t->gz), pl->p.road_width, 0) / pl->p.road_width + t->rough);
            if (work < best - 1e-3) { best = work; pl->node_sample[n] = id; }
        }
    }
}

/* ------------------------------------------------------------------ A* */
#define NDIR 16
static const int DX[NDIR] = { 1, 1, 0, -1, -1, -1, 0, 1, 2, 1, -1, -2, -2, -1, 1, 2 };
static const int DZ[NDIR] = { 0, 1, 1, 1, 0, -1, -1, -1, 1, 2, 2, 1, -1, -2, -2, -1 };

typedef struct { double f; int s; } hitem;
typedef struct { hitem* a; int n, cap; } heap;

static int heap_push(heap* h, double f, int s) {
    hitem* a = (hitem*)grow(h->a, &h->cap, h->n + 1, sizeof(hitem));
    if (!a) return 0;
    h->a = a;
    int i = h->n++;
    while (i > 0) {
        int p = (i - 1) / 2;
        if (h->a[p].f <= f) break;
        h->a[i] = h->a[p];
        i = p;
    }
    h->a[i].f = f; h->a[i].s = s;
    return 1;
}
static hitem heap_pop(heap* h) {
    hitem top = h->a[0], last = h->a[--h->n];
    int i = 0;
    for (;;) {
        int l = 2 * i + 1, r = l + 1, m = i;
        double fm = last.f;
        if (l < h->n && h->a[l].f < fm) { m = l; fm = h->a[l].f; }
        if (r < h->n && h->a[r].f < fm) m = r;
        if (m == i) break;
        h->a[i] = h->a[m];
        i = m;
    }
    if (h->n) h->a[i] = last;
    return top;
}

static double dir_angle(int d) { return atan2((double)DZ[d], (double)DX[d]); }

/* ------------------------------------------------------------------ guides */
static int forbidden_at(const rp_planner* pl, double x, double z) {
    for (int i = 0; i < pl->ng; i++) {
        const rp_guide* g = &pl->guides[i];
        if (g->kind != RP_GUIDE_AVOID || g->strength > 0) continue;
        double dx = x - g->x, dz = z - g->z;
        if (dx * dx + dz * dz < g->radius * g->radius) return 1;
    }
    return 0;
}

/* prefer: multiply by (1 - discount); avoid (soft): add per metre. Measured at the step's middle. */
static double guide_adjust(const rp_planner* pl, double c, double mx, double mz, double len) {
    for (int i = 0; i < pl->ng; i++) {
        const rp_guide* g = &pl->guides[i];
        if (g->radius <= 0) continue;
        double d = hypot(mx - g->x, mz - g->z);
        if (d >= g->radius) continue;
        double t = 1.0 - d / g->radius;
        if (g->kind == RP_GUIDE_PREFER) {
            double f = fmin(fmax(g->strength, 0.0), 0.9) * fmin(1.0, 2.0 * t); /* full in the inner half */
            c *= 1.0 - f;
        } else if (g->kind == RP_GUIDE_AVOID && g->strength > 0) {
            c += g->strength * len * t;
        }
    }
    return c;
}

static double depth_cost(double d, double limit);

/* earthwork, per metre of road width, to bring a road `m` metres off the height it must reach back to it at the max
 * grade: a wedge m long by m / grade_max, dearer the deeper it is, as in the grade fit */
static double wedge(const rp_params* p, double m) {
    if (m <= 0) return 0;
    return 0.5 * m * (m / p->grade_max) * (p->depth_max > 0 ? 1 + m / p->depth_max : 1);
}

/* cost of one step u -> v, without the turn and the road's height (run_astar). The road's own height is carried along the path: it follows the ground but climbs or drops
 * no more than grade_max, so a long climb steeper than that leaves the road further and further from the ground and
 * the cut or fill grows, as it would on the real road */
static double edge_cost(const rp_planner* pl, const sample* su, const sample* sv, double soil_u, double soil_v, double* own) {
    const rp_params* p = &pl->p;
    double dx = sv->x - su->x, dz = sv->z - su->z;
    double len = sqrt(dx * dx + dz * dz);
    if (len < 1e-6) len = 1e-6;
    double dh = fabs(sv->h - su->h);
    double s = dh / len;
    double soil = 0.5 * (soil_u + soil_v);

    double c = p->w_dist * len;

    /* earthwork to bring the step down to grade_max. A height jump `excess` above what the max
       grade allows needs a ramp of excess / grade_max metres to absorb it, so the cut/fill is a
       wedge 0.5 * excess * (excess / grade_max) * width (at least the wedge over the step itself).
       Normalised by the road width and 1 m depth -> metres of "equivalent road". */
    double excess = dh - p->grade_max * len;
    if (excess > 0) {                                     /* the step itself */
        double ramp = fmax(len, excess / p->grade_max);
        c += p->w_earth * soil * 0.5 * excess * ramp;
    }
    *own = excess > 0 ? 0.5 * excess * len : 0;           /* counted here, not again for the road's height */

    /* grade discomfort between ideal and max */
    if (s > p->grade_ideal && p->grade_max > p->grade_ideal) {
        double t = (fmin(s, p->grade_max) - p->grade_ideal) / (p->grade_max - p->grade_ideal);
        c += p->w_grade * len * t * t;
    }

    /* bad ground (rock, mud): extra per metre */
    if (soil > 1.0) c += p->w_soil * len * (soil - 1.0);

    if (pl->ng) c = guide_adjust(pl, c, 0.5 * (su->x + sv->x), 0.5 * (su->z + sv->z), len);

    return c;
}

/* A diagonal or L-shaped step passes between other nodes: a step from low ground to low ground
 * could slip through the corner of a wall. The cells it crosses are checked for a bump above
 * (or a dip below) the straight line between the two ends, costed like a step's earthwork. */
static double crossing_cost(const rp_planner* pl, int gx, int gz, int d, const sample* su, const sample* sv) {
    int ax = DX[d], az = DZ[d];
    if (ax == 0 || az == 0) return 0;
    int mid[2][2];
    int m = 0;
    if (abs(ax) == 1 && abs(az) == 1) {           /* diagonal: the two side cells */
        mid[0][0] = ax; mid[0][1] = 0; mid[1][0] = 0; mid[1][1] = az; m = 2;
    } else {                                      /* L move: the straight and the diagonal cell */
        int sx = ax > 0 ? 1 : -1, sz = az > 0 ? 1 : -1;
        if (abs(ax) == 2) { mid[0][0] = sx; mid[0][1] = 0; }
        else { mid[0][0] = 0; mid[0][1] = sz; }
        mid[1][0] = sx; mid[1][1] = sz; m = 2;
    }
    double len = hypot(sv->x - su->x, sv->z - su->z);
    double worst = 0;
    for (int i = 0; i < m; i++) {
        int nx = gx + mid[i][0], nz = gz + mid[i][1];
        if (nx < 0 || nz < 0 || nx >= pl->gw || nz >= pl->gh) continue;
        int v = pl->grid_node[(size_t)nz * pl->gw + nx];
        if (v < 0) continue;
        const sample* o = &pl->s[pl->node_sample[v]];
        double bump = fabs(o->h - 0.5 * (su->h + sv->h)) - pl->p.grade_max * 0.5 * len;
        if (bump > worst) worst = bump;
    }
    if (worst <= 0) return 0;
    double ramp = fmax(len, worst / pl->p.grade_max);
    /* half weight: the step passes near those cells, not over their centre */
    return 0.5 * pl->p.w_earth * 0.5 * worst * ramp;
}

/* what lies between the two ends of a step: as read, or guessed from the ground around them */
static double between_cost(const rp_planner* pl, int gx, int gz, int d, int u, int v, double len, int* was_read) {
    double soil = 0.5 * (pl->soil[u] + pl->soil[v]);
    const link* l = find_link(pl, u, v);
    if (was_read) *was_read = l != NULL;
    if (l) return pl->p.w_earth * soil * l->extra;
    return crossing_cost(pl, gx, gz, d, &pl->s[u], &pl->s[v]) + pl->p.w_earth * soil * 0.5 * (pl->pt[u].rough + pl->pt[v].rough) * len;
}

static void work_out(rp_planner* pl, int node, int d) {
    step* t = &pl->steps[node * NDIR + d];
    int cell = pl->node_cell[node], gx = cell % pl->gw, gz = cell / pl->gw, nx = gx + DX[d], nz = gz + DZ[d];
    t->to = -1;
    if (nx < 0 || nz < 0 || nx >= pl->gw || nz >= pl->gh) return;
    int v = pl->grid_node[(size_t)nz * pl->gw + nx];
    if (v < 0) return;
    int a = pl->node_sample[node], b = pl->node_sample[v];
    const sample *su = &pl->s[a], *sv = &pl->s[b];
    if (pl->ng && v != pl->goal_node &&
        (forbidden_at(pl, sv->x, sv->z) || forbidden_at(pl, 0.5 * (su->x + sv->x), 0.5 * (su->z + sv->z)))) return;
    double dx = sv->x - su->x, dz = sv->z - su->z, len = sqrt(dx * dx + dz * dz), own;
    double c = edge_cost(pl, su, sv, pl->soil[a], pl->soil[b], &own);
    if (pl->p.has_area && fmax(edge_over(&pl->p, su->x, su->z), edge_over(&pl->p, sv->x, sv->z)) > 0)
        c += 4 * (pl->p.w_dist + pl->p.w_earth) * len;     /* out of the edge strip by the short way */
    t->to = v; t->len = (float)len; t->fixed = (float)c; t->own = (float)own;
    t->between = (float)between_cost(pl, gx, gz, d, a, b, len, NULL);
    t->su = (float)side_slope(&pl->pt[a], dx, dz); t->sv = (float)side_slope(&pl->pt[b], dx, dz);
    t->soil = (float)(0.5 * (pl->soil[a] + pl->soil[b]));
}

static int run_astar(rp_planner* pl, double* out_cost) {
    if (!pl->steps) {
        pl->steps = (step*)malloc(sizeof(step) * (size_t)pl->nnodes * NDIR);
        if (!pl->steps) return 0;
        for (int i = 0; i < pl->nnodes * NDIR; i++) pl->steps[i].to = -2;
    }
    double turn[NDIR + 1][NDIR];                          /* change of direction, in units of 45 degrees, squared, times one cell */
    for (int i = 0; i <= NDIR; i++) for (int d = 0; d < NDIR; d++) {
        double a = i < NDIR ? fabs(dir_angle(d) - dir_angle(i)) : 0;
        if (a > M_PI) a = 2 * M_PI - a;
        a /= M_PI / 4;
        turn[i][d] = pl->p.w_curve * pl->cell * a * a;
    }
    int nst = pl->nnodes * (NDIR + 1);
    double* g = (double*)malloc(sizeof(double) * (size_t)nst);
    int* parent = (int*)malloc(sizeof(int) * (size_t)nst);
    unsigned char* closed = (unsigned char*)calloc((size_t)nst, 1);
    double* road = (double*)malloc(sizeof(double) * (size_t)nst);
    heap h = { 0 };
    int found = -1;
    double* far_ = (double*)malloc(sizeof(double) * (size_t)pl->nnodes);   /* straight to the goal */
    if (!g || !parent || !closed || !road || !far_) goto out;
    for (int i = 0; i < nst; i++) { g[i] = DBL_MAX; parent[i] = -1; }

    const sample* goal = &pl->s[pl->node_sample[pl->goal_node]];
    for (int i = 0; i < pl->nnodes; i++) { const sample* q = &pl->s[pl->node_sample[i]]; far_[i] = hypot(goal->x - q->x, goal->z - q->z); }
    int s0 = pl->start_node * (NDIR + 1) + NDIR;
    g[s0] = 0;
    /* the height the road must reach at the goal: a state too far above or below it for the distance left, at the
       max grade, pays the earthwork it will need at least (the search sees early that the end is out of reach) */
    double target = pl->p.fix_end ? pl->p.h_end : goal->h;
    #define HEUR(node, rh) (pl->hscale * far_[node] + pl->p.w_earth * wedge(&pl->p, fabs((rh) - target) - pl->p.grade_max * far_[node]))
    {
        const sample* st = &pl->s[pl->node_sample[pl->start_node]];
        road[s0] = pl->p.fix_start ? pl->p.h_start : st->h;
        heap_push(&h, HEUR(pl->start_node, road[s0]), s0);
    }
    /* tiny random tie-break so equal-cost alternatives differ by seed */
    uint64_t tie = pl->rng ^ 0xA5A5A5A5ull;

    while (h.n) {
        hitem it = heap_pop(&h);
        int st = it.s;
        if (closed[st]) continue;
        closed[st] = 1;
        int node = st / (NDIR + 1), pd = st % (NDIR + 1);
        if (pd == NDIR) pd = -1;
        if (node == pl->goal_node) { found = st; break; }
        const double limit = pl->p.depth_max, w = pl->p.road_width, off_u = road[st] - pl->s[pl->node_sample[node]].h, deep_u = depth_cost(off_u, limit);
        for (int d = 0; d < NDIR; d++) {
            step* t = &pl->steps[node * NDIR + d];
            if (t->to == -2) work_out(pl, node, d);
            if (t->to < 0) continue;
            int v = t->to;
            if (closed[v * (NDIR + 1) + d]) continue;
            const double hv = pl->s[pl->node_sample[v]].h, up = pl->p.grade_max * t->len;
            double rv = fmin(fmax(hv, road[st] - up), road[st] + up);
            /* the road off the ground, from earlier steps; making it flat across: free on a road that is there already */
            double off = 0.5 * (deep_u + depth_cost(rv - hv, limit)) * t->len;
            double c = t->fixed + t->between + turn[pd < 0 ? NDIR : pd][d] + pl->p.w_earth * t->soil *
                (fmax(off - t->own, 0) + 0.5 * (side_area(t->su, w, off_u) + side_area(t->sv, w, rv - hv)) / w * t->len);
            int ns = v * (NDIR + 1) + d;
            double ng = g[st] + c;
            if (ng < g[ns]) {
                g[ns] = ng;
                parent[ns] = st;
                road[ns] = rv;
                double hcost = HEUR(v, rv);
                double eps = rng_unit(&tie) * 1e-6 * pl->cell;
                if (!heap_push(&h, ng + hcost + eps, ns)) goto out;
            }
        }
    }

    if (found >= 0) {
        int n = 0;
        for (int st = found; st >= 0; st = parent[st]) n++;
        rp_vec2* path = (rp_vec2*)malloc(sizeof(rp_vec2) * (size_t)n);
        double* rel = (double*)malloc(sizeof(double) * (size_t)n);
        int* sts = (int*)malloc(sizeof(int) * (size_t)n);
        int* ids = (int*)malloc(sizeof(int) * (size_t)n);
        double* guess = (double*)malloc(sizeof(double) * (size_t)n);
        if (!path || !rel || !ids || !guess || !sts) { free(sts); free(path); free(rel); free(ids); free(guess); found = -1; goto out; }
        int i = n - 1;
        for (int st = found; st >= 0; st = parent[st], i--) {
            int node = st / (NDIR + 1);
            const sample* sm = &pl->s[pl->node_sample[node]];
            path[i].x = sm->x; path[i].z = sm->z;
            sts[i] = st; ids[i] = pl->node_sample[node]; guess[i] = 0;      /* guess[i]: the step that arrives at i */
            if (parent[st] >= 0) {
                int from = parent[st] / (NDIR + 1), fc = pl->node_cell[from], fs = pl->node_sample[from], was_read;
                double c = between_cost(pl, fc % pl->gw, fc / pl->gw, st % (NDIR + 1), fs, ids[i], hypot(sm->x - pl->s[fs].x, sm->z - pl->s[fs].z), &was_read);
                guess[i] = was_read ? -1 : c;
            }
            /* relief: the steepest excess to a neighbour, for widening the next corridor */
            int cell = pl->node_cell[node], gx = cell % pl->gw, gz = cell / pl->gw;
            double r = 0;
            for (int d = 0; d < 8; d++) {
                int nx = gx + DX[d], nz = gz + DZ[d];
                if (nx < 0 || nz < 0 || nx >= pl->gw || nz >= pl->gh) continue;
                int v = pl->grid_node[(size_t)nz * pl->gw + nx];
                if (v < 0) continue;
                const sample* o = &pl->s[pl->node_sample[v]];
                double ex = fabs(o->h - sm->h) - pl->p.grade_max * hypot(o->x - sm->x, o->z - sm->z);
                if (ex > r) r = ex;
            }
            rel[i] = r;
        }
        free(pl->path); free(pl->path_relief); free(pl->path_s); free(pl->path_guess); free(pl->path_st);
        pl->path_st = sts; pl->path_s = ids; pl->path_guess = guess;
        pl->path = path; pl->path_relief = rel; pl->npath = n;
        *out_cost = g[found];
    }
out:
    #undef HEUR
    free(g); free(parent); free(closed); free(road); free(far_); free(h.a);
    return found >= 0;
}

/* the last searched path becomes the base of the next corridor */
static void accept_path(rp_planner* pl) {
    free(pl->cpath); free(pl->crelief);
    pl->cpath = (rp_vec2*)malloc(sizeof(rp_vec2) * (size_t)pl->npath);
    pl->crelief = (double*)malloc(sizeof(double) * (size_t)pl->npath);
    if (!pl->cpath || !pl->crelief) { pl->ncpath = 0; return; }
    memcpy(pl->cpath, pl->path, sizeof(rp_vec2) * (size_t)pl->npath);
    memcpy(pl->crelief, pl->path_relief, sizeof(double) * (size_t)pl->npath);
    pl->ncpath = pl->npath;
}

/* ------------------------------------------------------------------ vertical alignment (DP) */
/* minimises sum w[i] * |grade - t| + lin[i] * grade, held at fix[i] where the rise allows.
 * fix[i]: the height wanted at i, NAN = free; the first and the last must have one.
 * w, lin may be NULL (1, 0); fix NULL: only the ends, at the terrain. */
/* what a metre of road costs for a cut or fill d metres deep: the volume, then dearer the deeper it is, and much
 * dearer past the limit, so that many shallow cuts win over one trench. Convex, as fit_haul needs. */
static double depth_cost(double d, double limit) {
    d = fabs(d);
    if (limit <= 0) return d;
    double over = d > limit ? d - limit : 0;
    return d + d * d / (2 * limit) + 10 * over + 10 * over * over / limit;
}

/* fmin and fmax leave a NAN out */
static void height_range(const double* t, const double* fix, int n, double* lo, double* hi) {
    *lo = *hi = t[0];
    for (int i = 0; i < n; i++) {
        *lo = fmin(*lo, t[i]); *hi = fmax(*hi, t[i]);
        if (fix) { *lo = fmin(*lo, fix[i]); *hi = fmax(*hi, fix[i]); }
    }
}

static int fit_grade(const double* t, int n, double max_rise, const double* gap, double step, double limit, double tol, const double* w,
                     const double* lin, const double* fix, double* grade) {
    if (n <= 0) return 0;
    double first = fix ? fix[0] : t[0], last = fix ? fix[n - 1] : t[n - 1];
    if (n == 1) { grade[0] = first; return 1; }
    double lo, hi;
    height_range(t, fix, n, &lo, &hi);
    if (step <= 0) step = 0.05;
    int B = (int)ceil((hi - lo) / step) + 1;
    if (B > 4000) { step = (hi - lo) / 3999.0; B = 4000; }
    if (B < 1) B = 1;

    double* prev = (double*)malloc(sizeof(double) * (size_t)B);
    double* cur = (double*)malloc(sizeof(double) * (size_t)B);
    int* arg = (int*)malloc(sizeof(int) * (size_t)B * (size_t)n);
    int* dq = (int*)malloc(sizeof(int) * (size_t)B);
    if (!prev || !cur || !arg || !dq) { free(prev); free(cur); free(arg); free(dq); return 0; }

    int b0 = (int)floor((first - lo) / step + 0.5);
    for (int b = 0; b < B; b++) { prev[b] = DBL_MAX; arg[b] = -1; }
    prev[b0] = 0;

    for (int i = 1; i < n; i++) {
        /* sliding window minimum of prev over [b-k, b+k]; with gap, max_rise is per metre and the gaps differ */
        int k = (int)floor((gap ? max_rise * gap[i - 1] : max_rise) / step + 1e-9);
        if (k < 0) k = 0;
        int head = 0, tail = 0, nexti = 0, held = fix && !isnan(fix[i]);
        for (int b = 0; b < B; b++) {
            int hiw = b + k < B - 1 ? b + k : B - 1;
            while (nexti <= hiw) {
                while (tail > head && prev[dq[tail - 1]] >= prev[nexti]) tail--;
                dq[tail++] = nexti++;
            }
            while (dq[head] < b - k) head++;
            int m = dq[head];
            double val = lo + b * step;
            double here = held ? 1e6 * depth_cost(fmax(0, fabs(val - fix[i]) - tol), limit) : (w ? w[i] : 1.0) * depth_cost(val - t[i], limit);
            cur[b] = prev[m] == DBL_MAX ? DBL_MAX : prev[m] + here + (lin ? lin[i] * (val - lo) : 0.0);
            arg[(size_t)i * B + b] = m;
        }
        double* sw = prev; prev = cur; cur = sw;
    }

    /* end at the height wanted if reachable, else at the nearest reachable one */
    int want = (int)floor((last - lo) / step + 0.5), be = -1;
    for (int b = 0; b < B; b++) if (prev[b] != DBL_MAX && (be < 0 || abs(b - want) < abs(be - want))) be = b;
    for (int i = n - 1; i >= 0; i--) {
        grade[i] = lo + be * step;
        if (i) be = arg[(size_t)i * B + be];
    }
    free(prev); free(cur); free(arg); free(dq);
    return 1;
}

int rp_fit_grade(const double* t, int n, double max_rise, double step, double* grade) {
    return fit_grade(t, n, max_rise, NULL, step, 0, 0, NULL, NULL, NULL, grade);
}

/* ------------------------------------------------------------------ dirt from the start to the end
 * A bulldozer pushes what it cuts forward. spare(i) = cut - fill from the start up to stake i, per metre of
 * road width. Where it is negative the dirt to fill with is still ahead, behind ground not yet passable. */
#define HAUL_BACK    (1.0 / 20.0)      /* 1 m3 missing along 20 m costs as much as 1 m3 of earthwork */
#define HAUL_FORWARD (1.0 / 2000.0)    /* pushing forward is almost free; nearer is still better */
#define HAUL_IMPORT  2.0               /* still missing at the end: it comes from outside the road */

/* earthwork + haul of a grade line; slope (may be NULL): derivative of the haul part by each grade height */
static double haul_cost(const double* t, const double* g, const double* w, const double* gap, int n, double w_haul,
                        double limit, double* slope) {
    double cost = 0, spare = 0;
    for (int i = 0; i < n; i++) {
        spare += w[i] * (t[i] - g[i]);
        double back = w_haul * (HAUL_BACK * gap[i] + (i == n - 1 ? HAUL_IMPORT : 0)), fwd = w_haul * HAUL_FORWARD * gap[i];
        double soft = 0.05 * (w[i] > 1 ? w[i] : 1);       /* rounds the corner at 0, for the search below */
        double miss = -spare, d;
        if (miss <= 0) { cost += fwd * spare; d = fwd; }
        else if (miss < soft) { cost += back * miss * miss / (2 * soft); d = -back * miss / soft; }
        else { cost += back * (miss - 0.5 * soft); d = -back; }
        cost += w[i] * depth_cost(t[i] - g[i], limit);
        if (slope) slope[i] = d;
    }
    if (slope) {                                          /* a height moves the spare dirt of every later stake */
        double sum = 0;
        for (int i = n - 1; i >= 0; i--) { sum += slope[i]; slope[i] = -w[i] * sum; }
    }
    return cost;
}

/* g comes in as the least-earthwork line and leaves as the line of least earthwork + haul. The cost is convex and
 * a blend of two lines within the max grade is within it too, so each round solves the DP with the haul cost
 * replaced by its slope and moves towards that line as far as it helps (conditional gradient). */
static int fit_haul(const double* t, const double* w, const double* gap, const double* fix, int n, double grade_max,
                    double step, double w_haul, double limit, double tol, double* g, double* out_cost) {
    double* buf = (double*)malloc(sizeof(double) * (size_t)n * 3);
    if (!buf) return 0;
    double *slope = buf, *d = buf + n, *m = buf + 2 * n;
    double lo, hi;
    height_range(t, fix, n, &lo, &hi);
    step = fmax(step, (hi - lo) / 800);
    double work = n * ((hi - lo) / step + 1);
    int rounds = (int)fmin(200, fmax(20, 3e7 / work)), still = 0;
    double best = haul_cost(t, g, w, gap, n, w_haul, limit, slope);
    for (int r = 0; r < rounds && still < 4; r++) {
        if (!fit_grade(t, n, grade_max, gap, step, limit, tol, w, slope, fix, d)) { free(buf); return 0; }
        double a = 0, b = 1;
        for (int k = 0; k < 24; k++) {                    /* how far: ternary search on a convex function */
            double x = a + (b - a) / 3, y = b - (b - a) / 3, cx, cy;
            for (int i = 0; i < n; i++) m[i] = g[i] + x * (d[i] - g[i]);
            cx = haul_cost(t, m, w, gap, n, w_haul, limit, NULL);
            for (int i = 0; i < n; i++) m[i] = g[i] + y * (d[i] - g[i]);
            cy = haul_cost(t, m, w, gap, n, w_haul, limit, NULL);
            if (cx <= cy) b = y; else a = x;
        }
        double x = 0.5 * (a + b);
        for (int i = 0; i < n; i++) m[i] = g[i] + x * (d[i] - g[i]);
        double c = haul_cost(t, m, w, gap, n, w_haul, limit, NULL);
        still = best - c < 1e-4 * best ? still + 1 : 0;
        if (c >= best) break;
        memcpy(g, m, sizeof(double) * (size_t)n);
        best = haul_cost(t, g, w, gap, n, w_haul, limit, slope);
    }
    *out_cost = best;
    free(buf);
    return 1;
}

/* ------------------------------------------------------------------ stations */
/* Chaikin corner cutting: smooths the zig-zag of the jittered grid, keeps the ends */
static void smooth_path(rp_planner* pl, int iterations) {
    for (int it = 0; it < iterations && pl->npath > 2; it++) {
        int n = pl->npath, m = 2 * (n - 1);
        rp_vec2* q = (rp_vec2*)malloc(sizeof(rp_vec2) * (size_t)m);
        double* r = (double*)malloc(sizeof(double) * (size_t)m);
        if (!q || !r) { free(q); free(r); return; }
        int k = 0;
        q[k] = pl->path[0]; r[k++] = pl->path_relief[0];
        /* a vertex next to rough ground (an obstacle's corner) is kept as it is: cutting it
           would move the road onto the obstacle */
        double rough = pl->p.relief_widen > 0 ? 0.25 * pl->p.relief_widen : 1.0;
        for (int i = 0; i + 1 < n; i++) {
            rp_vec2 a = pl->path[i], b = pl->path[i + 1];
            int keep_a = pl->path_relief[i] > rough, keep_b = pl->path_relief[i + 1] > rough;
            if (i > 0 && !keep_a) { q[k].x = 0.75 * a.x + 0.25 * b.x; q[k].z = 0.75 * a.z + 0.25 * b.z; r[k++] = pl->path_relief[i]; }
            if (i + 2 < n) {
                if (keep_b) { q[k] = b; r[k++] = pl->path_relief[i + 1]; }
                else { q[k].x = 0.25 * a.x + 0.75 * b.x; q[k].z = 0.25 * a.z + 0.75 * b.z; r[k++] = pl->path_relief[i + 1]; }
            }
        }
        q[k] = pl->path[n - 1]; r[k++] = pl->path_relief[n - 1];
        free(pl->path); free(pl->path_relief);
        pl->path = q; pl->path_relief = r; pl->npath = k;
        pl->res.path = pl->path; pl->res.path_count = pl->npath;   /* the result must not keep the freed path */
    }
}

/* ------------------------------------------------------------------ the centre line as a spline
 * The searched path zig-zags on the jittered grid. Its control points are the few that keep it within spline_tol
 * (Douglas-Peucker), a natural cubic spline goes through them (chord-length parameter: C2, the curvature never jumps,
 * zero at both ends; the same curve as a chain of cubic Beziers). Where it bends tighter than min_radius the control
 * points there are pulled toward their neighbours, and dropped as a last resort: two points are a straight line. */
static void dp_keep(const rp_vec2* p, int i, int j, double tol, char* keep) {
    if (j - i < 2) return;
    double dx = p[j].x - p[i].x, dz = p[j].z - p[i].z, l = hypot(dx, dz), far = -1;
    int at = -1;
    for (int k = i + 1; k < j; k++) {
        double d = l > 1e-9 ? fabs((p[k].x - p[i].x) * dz - (p[k].z - p[i].z) * dx) / l : hypot(p[k].x - p[i].x, p[k].z - p[i].z);
        if (d > far) { far = d; at = k; }
    }
    if (far <= tol) return;
    keep[at] = 1;
    dp_keep(p, i, at, tol, keep);
    dp_keep(p, at, j, tol, keep);
}

/* natural spline second derivatives m[] of y over t[] (n >= 2); w: 2n scratch */
static void spline_m(const double* t, const double* y, int n, double* m, double* w) {
    double *c = w, *r = w + n;
    m[0] = m[n - 1] = 0;
    if (n < 3) return;
    c[0] = 0; r[0] = 0;
    for (int i = 1; i < n - 1; i++) {
        double h0 = t[i] - t[i - 1], h1 = t[i + 1] - t[i];
        double rhs = 6 * ((y[i + 1] - y[i]) / h1 - (y[i] - y[i - 1]) / h0);
        double den = 2 * (h0 + h1) - h0 * c[i - 1];
        c[i] = h1 / den;
        r[i] = (rhs - h0 * r[i - 1]) / den;
    }
    for (int i = n - 2; i >= 1; i--) m[i] = r[i] - c[i] * m[i + 1];
}

typedef struct { int n; double *t, *x, *z, *mx, *mz, *w; } spline;

static void spline_fit(spline* s, const rp_vec2* q, int n) {
    s->n = n;
    s->t[0] = 0;
    for (int i = 0; i < n; i++) { s->x[i] = q[i].x; s->z[i] = q[i].z; }
    for (int i = 1; i < n; i++) s->t[i] = s->t[i - 1] + fmax(hypot(q[i].x - q[i - 1].x, q[i].z - q[i - 1].z), 1e-6);
    spline_m(s->t, s->x, n, s->mx, s->w);
    spline_m(s->t, s->z, n, s->mz, s->w);
}

/* the point at u in [0, 1] of span i; d1, d2: first and second derivatives (x, z) */
static rp_vec2 spline_at(const spline* s, int i, double u, double* d1, double* d2) {
    double h = s->t[i + 1] - s->t[i], A = 1 - u, B = u;
    double xy[2][2] = { { s->x[i], s->x[i + 1] }, { s->z[i], s->z[i + 1] } }, mm[2][2] = { { s->mx[i], s->mx[i + 1] }, { s->mz[i], s->mz[i + 1] } };
    double v[2];
    for (int k = 0; k < 2; k++) {
        v[k] = A * xy[k][0] + B * xy[k][1] + ((A * A * A - A) * mm[k][0] + (B * B * B - B) * mm[k][1]) * h * h / 6;
        if (d1) d1[k] = (xy[k][1] - xy[k][0]) / h - (3 * A * A - 1) / 6 * h * mm[k][0] + (3 * B * B - 1) / 6 * h * mm[k][1];
        if (d2) d2[k] = A * mm[k][0] + B * mm[k][1];
    }
    rp_vec2 p = { v[0], v[1] };
    return p;
}

/* the tightest curvature (1/m) in span i */
static double span_bend(const spline* s, int i) {
    double most = 0;
    for (int k = 0; k <= 24; k++) {
        double d1[2], d2[2];
        spline_at(s, i, k / 24.0, d1, d2);
        double sp = d1[0] * d1[0] + d1[1] * d1[1];
        if (sp < 1e-12) continue;
        double kap = fabs(d1[0] * d2[1] - d1[1] * d2[0]) / (sp * sqrt(sp));
        if (kap > most) most = kap;
    }
    return most;
}

/* 1 = pl->path is now the spline (dense), 0 = no memory (the path is left as it was) */
static int fit_spline(rp_planner* pl) {
    int n = pl->npath;
    if (n < 3) return 1;
    char* keep = (char*)calloc((size_t)n, 1);
    rp_vec2* q = (rp_vec2*)malloc(sizeof(rp_vec2) * (size_t)n);
    double* buf = (double*)malloc(sizeof(double) * (size_t)n * 7);
    if (!keep || !q || !buf) { free(keep); free(q); free(buf); return 0; }
    keep[0] = keep[n - 1] = 1;
    dp_keep(pl->path, 0, n - 1, fmax(pl->p.spline_tol, 0.25), keep);
    int m = 0;
    for (int i = 0; i < n; i++) if (keep[i]) q[m++] = pl->path[i];
    free(keep);
    spline s = { 0, buf, buf + n, buf + 2 * n, buf + 3 * n, buf + 4 * n, buf + 5 * n };
    const double lim = pl->p.min_radius > 0 ? 1.0 / pl->p.min_radius : 0;
    char* bad = (char*)malloc((size_t)n);
    if (!bad) { free(q); free(buf); return 0; }
    for (int round = 0; lim > 0 && m > 2; round++) {
        spline_fit(&s, q, m);
        int any = 0, worst = -1;
        double wk = 0;
        memset(bad, 0, (size_t)m);
        for (int i = 0; i + 1 < m; i++) {
            double kap = span_bend(&s, i);
            if (kap > lim * 1.001) { bad[i] = bad[i + 1] = 1; any = 1; }
            if (kap > wk) { wk = kap; worst = i; }
        }
        if (!any) break;
        if (round < 120) {                                /* pull the points of the tight spans toward their neighbours */
            rp_vec2 prev = q[0];
            for (int j = 1; j + 1 < m; j++) {
                rp_vec2 cur = q[j];
                if (bad[j]) { q[j].x += 0.35 * (0.5 * (prev.x + q[j + 1].x) - cur.x); q[j].z += 0.35 * (0.5 * (prev.z + q[j + 1].z) - cur.z); }
                prev = cur;
            }
        } else {                                          /* still tight: drop the inner point of the worst span */
            int j = worst + 1 < m - 1 ? worst + 1 : worst;
            if (j <= 0 || j >= m - 1) break;
            memmove(q + j, q + j + 1, sizeof(rp_vec2) * (size_t)(m - j - 1));
            m--;
            round = 100;                                  /* a few pulls more, then drop again */
        }
    }
    free(bad);
    spline_fit(&s, q, m);
    /* the dense centre line: a point every half metre at most */
    int total = 1;
    for (int i = 0; i + 1 < m; i++) total += (int)ceil((s.t[i + 1] - s.t[i]) / 0.5);
    rp_vec2* out = (rp_vec2*)malloc(sizeof(rp_vec2) * (size_t)total);
    double* rel = (double*)calloc((size_t)total, sizeof(double));
    if (!out || !rel) { free(out); free(rel); free(q); free(buf); return 0; }
    int k = 0;
    double most = 0;
    for (int i = 0; i + 1 < m; i++) {
        int per = (int)ceil((s.t[i + 1] - s.t[i]) / 0.5);
        for (int j = 0; j < per; j++) out[k++] = spline_at(&s, i, (double)j / per, NULL, NULL);
        if (m > 2) most = fmax(most, span_bend(&s, i));
    }
    out[k++] = q[m - 1];
    pl->res.radius = most > 1e-9 ? 1.0 / most : 0;
    free(q); free(buf);
    free(pl->path); free(pl->path_relief);
    pl->path = out; pl->path_relief = rel; pl->npath = k;
    pl->res.path = pl->path; pl->res.path_count = pl->npath;
    return 1;
}

static void build_stations(rp_planner* pl) {
    if (!fit_spline(pl)) smooth_path(pl, 2);
    double total = 0;
    for (int i = 0; i + 1 < pl->npath; i++) total += hypot(pl->path[i + 1].x - pl->path[i].x, pl->path[i + 1].z - pl->path[i].z);
    double sp = pl->p.station_spacing > 0.5 ? pl->p.station_spacing : 0.5;
    /* even gaps, none longer than asked: a short gap left at the end would be a step, not a ramp */
    int n = (int)ceil(total / sp - 1e-6) + 1;
    if (n < 2) n = 2;
    sp = total / (n - 1);
    pl->st_pos = (rp_vec2*)malloc(sizeof(rp_vec2) * (size_t)n);
    pl->st_ch = (double*)malloc(sizeof(double) * (size_t)n);
    pl->st_sample = (int*)malloc(sizeof(int) * (size_t)n);
    if (!pl->st_pos || !pl->st_ch || !pl->st_sample) { pl->st = RP_FAILED; return; }
    int seg = 0; double seg_start = 0;
    pl->nst = 0;
    for (int k = 0; k < n; k++) {
        double ch = k == n - 1 ? total : k * sp;
        while (seg + 1 < pl->npath - 1) {
            double l = hypot(pl->path[seg + 1].x - pl->path[seg].x, pl->path[seg + 1].z - pl->path[seg].z);
            if (seg_start + l >= ch) break;
            seg_start += l; seg++;
        }
        rp_vec2 a = pl->path[seg], b = pl->path[seg + 1 < pl->npath ? seg + 1 : seg];
        double l = hypot(b.x - a.x, b.z - a.z);
        double t = l > 1e-9 ? (ch - seg_start) / l : 0;
        if (t < 0) t = 0;
        if (t > 1) t = 1;
        rp_vec2 p = { a.x + (b.x - a.x) * t, a.z + (b.z - a.z) * t };
        int i = pl->nst++;
        pl->st_pos[i] = p;
        pl->st_ch[i] = ch;
        pl->st_sample[i] = sample_at(pl, p.x, p.z, 0.05);
        if (pl->st_sample[i] < 0) { pl->st = RP_FAILED; return; }
    }
    /* the ground between the stakes, along the path; h holds the probe until its height is in */
    double gap = pl->p.ground_step > 0 ? pl->p.ground_step : sp;
    int per = (int)fmin(sp / gap + 0.5, 256);
    per = pl->p.ground_step > 0 ? per < 1 ? 1 : per : 0;
    pl->res.ground = per ? (rp_ground*)malloc(sizeof(rp_ground) * (size_t)per * (size_t)n) : NULL;
    seg = 0; seg_start = 0;
    for (int i = 0; pl->res.ground && i + 1 < pl->nst; i++)
        for (int k = 0; k < per; k++) {
            double ch = pl->st_ch[i] + (k + 0.2 + 0.6 * rng_unit(&pl->prng)) / per * sp;
            while (seg + 1 < pl->npath - 1) {
                double l = hypot(pl->path[seg + 1].x - pl->path[seg].x, pl->path[seg + 1].z - pl->path[seg].z);
                if (seg_start + l >= ch) break;
                seg_start += l; seg++;
            }
            rp_vec2 a = pl->path[seg], b = pl->path[seg + 1];
            double l = hypot(b.x - a.x, b.z - a.z), t = l > 1e-9 ? fmin(fmax((ch - seg_start) / l, 0), 1) : 0;
            double x = a.x + (b.x - a.x) * t, z = a.z + (b.z - a.z) * t;
            if (!add_line(pl, pl->st_sample[i], x, z, x, z, 1)) { pl->st = RP_FAILED; return; }
            rp_ground g = { ch, pl->npb - 1 };
            pl->res.ground[pl->res.ground_count++] = g;
        }
    pl->st = pl->pending ? RP_SAMPLING : RP_READY;
}

/* The road is straight from stake to stake, the ground is not. Every reading is shared by the two stakes beside it, by
 * distance: w[i] metres of road and their mean height for stake i. The dirt balance is then exact with both. */
static void ground_at_stakes(const rp_result* o, double* w, double* mean) {
    const rp_stake* s = o->stakes;
    for (int i = 0; i < o->stake_count; i++) w[i] = mean[i] = 0;
    for (int i = 0, j = 0; i + 1 < o->stake_count; i++) {
        double a = s[i].station, l = s[i + 1].station - a, f0 = 0, h0 = s[i].terrain;
        for (int last = 0; !last;) {
            last = j >= o->ground_count || o->ground[j].station >= s[i + 1].station;
            double f = last ? 1 : (o->ground[j].station - a) / l, h = last ? s[i + 1].terrain : o->ground[j].h, q = 0.5 * (f - f0) * l;
            w[i] += q * (2 - f0 - f); w[i + 1] += q * (f0 + f);
            mean[i] += q * ((1 - f0) * h0 + (1 - f) * h); mean[i + 1] += q * (f0 * h0 + f * h);
            f0 = f; h0 = h; j += !last;
        }
    }
    for (int i = 0; i < o->stake_count; i++) mean[i] = w[i] > 1e-9 ? mean[i] / w[i] : s[i].terrain;
}

/* the volumes of the grade in the stakes, over every reading; returns its depth_cost */
static double add_up(rp_result* o, const double* w, const double* mean, double width, double limit) {
    rp_stake* s = o->stakes;
    double cost = 0, spare = 0;
    o->cut = o->fill = o->side = 0;
    for (int i = 0; i < o->stake_count; i++) {
        s[i].delta = s[i].worst = s[i].grade - s[i].terrain;
        s[i].spare = spare += w[i] * (mean[i] - s[i].grade) * width;
        double half = 0.5 * (s[i + 1 < o->stake_count ? i + 1 : i].station - s[i ? i - 1 : 0].station);
        o->side += half * side_area(s[i].side, width, s[i].delta);
    }
    for (int i = 0, j = 0; i + 1 < o->stake_count; i++) {
        double a = s[i].station, l = s[i + 1].station - a, f0 = 0, d0 = s[i].delta;
        for (int last = 0; !last;) {
            last = j >= o->ground_count || o->ground[j].station >= s[i + 1].station;
            double f = last ? 1 : (o->ground[j].station - a) / l;
            double d = last ? s[i + 1].delta : s[i].grade + (s[i + 1].grade - s[i].grade) * f - o->ground[j].h, q = 0.5 * (f - f0) * l;
            o->fill += q * width * (fmax(d0, 0) + fmax(d, 0)); o->cut += q * width * (fmax(-d0, 0) + fmax(-d, 0));
            cost += q * (depth_cost(d0, limit) + depth_cost(d, limit));
            rp_stake* near_ = &s[f < 0.5 ? i : i + 1];
            if (fabs(d) > fabs(near_->worst)) near_->worst = d;
            f0 = f; d0 = d; j += !last;
        }
    }
    o->cut += 0.5 * o->side; o->fill += 0.5 * o->side;        /* cut on one side, filled on the other */
    return cost;
}

static void finish(rp_planner* pl) {
    rp_result* r = &pl->res;
    int n = pl->nst;
    double* t = (double*)malloc(sizeof(double) * (size_t)n);
    double* gl = (double*)malloc(sizeof(double) * (size_t)n);
    double* w = (double*)malloc(sizeof(double) * (size_t)n);
    r->stakes = (rp_stake*)calloc((size_t)n, sizeof(rp_stake));
    if (!t || !gl || !w || !r->stakes) { free(t); free(gl); free(w); pl->st = RP_FAILED; return; }
    r->stake_count = n;
    for (int i = 0; i < n; i++) { r->stakes[i].station = pl->st_ch[i]; r->stakes[i].terrain = pl->s[pl->st_sample[i]].h; }
    ground_at_stakes(r, w, t);
    double rise = pl->p.grade_max * (n > 1 ? pl->st_ch[1] - pl->st_ch[0] : 0);   /* the stations are evenly spaced */
    double* fix = (double*)malloc(sizeof(double) * (size_t)n);
    if (fix) {
        for (int i = 0; i < n; i++) fix[i] = NAN;
        fix[0] = pl->p.fix_start ? pl->p.h_start : r->stakes[0].terrain;
        fix[n - 1] = pl->p.fix_end ? pl->p.h_end : r->stakes[n - 1].terrain;
    }
    int fits = fix && fit_grade(t, n, rise, NULL, pl->p.grade_step, 0, pl->p.fix_tol, NULL, NULL, fix, gl);
    free(fix);
    if (!fits) { free(t); free(gl); free(w); pl->st = RP_FAILED; return; }
    r->max_grade = 0;
    for (int i = 0; i < n; i++) {
        rp_stake* s = &r->stakes[i];
        s->x = pl->st_pos[i].x; s->z = pl->st_pos[i].z; s->grade = gl[i];
        rp_vec2 from = pl->st_pos[i ? i - 1 : 0], to = pl->st_pos[i + 1 < n ? i + 1 : i];
        s->side = side_slope(&pl->pt[pl->st_sample[i]], to.x - from.x, to.z - from.z);
        double before = i > 0 ? pl->st_ch[i] - pl->st_ch[i - 1] : 0;
        if (before > 1e-6) r->max_grade = fmax(r->max_grade, fabs(gl[i] - gl[i - 1]) / before);
    }
    add_up(r, w, t, pl->p.road_width, 0);
    free(w);
    free(t); free(gl);
    r->path = pl->path; r->path_count = pl->npath;
    r->length = n ? pl->st_ch[n - 1] : 0;
    r->samples = pl->asked;
    pl->st = RP_DONE;
}

/* ------------------------------------------------------------------ public */
rp_planner* rp_create(const rp_params* p, rp_vec2 a, rp_vec2 b) { return rp_create_guided(p, a, b, NULL, 0); }

rp_planner* rp_create_guided(const rp_params* p, rp_vec2 a, rp_vec2 b, const rp_guide* g, int ng) {
    rp_planner* pl = (rp_planner*)calloc(1, sizeof *pl);
    if (!pl) return NULL;
    double strongest = 0;
    if (ng > 0) {
        pl->guides = (rp_guide*)malloc(sizeof(rp_guide) * (size_t)ng);
        if (!pl->guides) { free(pl); return NULL; }
        for (int i = 0; i < ng; i++) {
            if (g[i].kind == RP_GUIDE_VIA) continue;
            pl->guides[pl->ng++] = g[i];
            if (g[i].kind == RP_GUIDE_PREFER) strongest = fmax(strongest, fmin(fmax(g[i].strength, 0.0), 0.9));
        }
    }
    pl->p = *p;
    if (pl->p.cell_fine <= 0) pl->p.cell_fine = 4;
    if (pl->p.cell_coarse < pl->p.cell_fine) pl->p.cell_coarse = pl->p.cell_fine;
    if (pl->p.grade_max <= 0) pl->p.grade_max = 0.12;
    if (pl->p.road_width <= 0) pl->p.road_width = 6;
    pl->a = a; pl->b = b;
    pl->rng = p->seed * 0x2545F4914F6CDD1Dull + 0x1234567ull;
    pl->prng = pl->rng ^ 0x5DEECE66D1234567ull;
    pl->hq = pl->p.cell_fine * 0.5;
    double L = hypot(b.x - a.x, b.z - a.z);
    double m = fmax(pl->p.margin * L, 2 * pl->p.cell_coarse);
    pl->bx0 = fmin(a.x, b.x) - m; pl->bx1 = fmax(a.x, b.x) + m;
    pl->bz0 = fmin(a.z, b.z) - m; pl->bz1 = fmax(a.z, b.z) + m;
    /* the road can be drawn to a preferred spot near this segment: take it into the area */
    for (int i = 0; i < pl->ng; i++) {
        const rp_guide* q = &pl->guides[i];
        if (q->kind != RP_GUIDE_PREFER) continue;
        double mx = 0.5 * (a.x + b.x), mz = 0.5 * (a.z + b.z);
        if (hypot(q->x - mx, q->z - mz) > 0.5 * L + m + q->radius) continue;
        double r = q->radius + p->cell_coarse;
        pl->bx0 = fmin(pl->bx0, q->x - r); pl->bx1 = fmax(pl->bx1, q->x + r);
        pl->bz0 = fmin(pl->bz0, q->z - r); pl->bz1 = fmax(pl->bz1, q->z + r);
    }
    if (pl->p.has_area) {                                     /* nothing to look for past the edge */
        pl->bx0 = fmin(fmax(pl->bx0, p->area_x0), fmin(a.x, b.x)); pl->bx1 = fmax(fmin(pl->bx1, p->area_x1), fmax(a.x, b.x));
        pl->bz0 = fmin(fmax(pl->bz0, p->area_z0), fmin(a.z, b.z)); pl->bz1 = fmax(fmin(pl->bz1, p->area_z1), fmax(a.z, b.z));
    }
    pl->hscale = pl->p.w_dist * (1.0 - strongest);
    pl->cell = pl->p.cell_coarse;
    pl->level = 0;
    pl->corr_mult = 1.0;
    if (L < 1e-3) { pl->st = RP_FAILED; snprintf(pl->text, sizeof pl->text, "inicio e fim no mesmo ponto"); return pl; }
    build_level(pl);
    set_text(pl);
    return pl;
}

void rp_destroy(rp_planner* pl) {
    if (!pl) return;
    free_level(pl);
    free(pl->pt); free(pl->pb);
    free(pl->s); free(pl->soil); free(pl->have); free(pl->open); free(pl->hash);
    free(pl->path); free(pl->path_relief); free(pl->cpath); free(pl->crelief);
    free(pl->st_pos); free(pl->st_ch); free(pl->st_sample);
    free(pl->res.stakes); free(pl->res.ground);
    free(pl->path_s); free(pl->path_guess); free(pl->path_st); free(pl->lk); free(pl->lkh); free(pl->bpath); free(pl->brelief);
    free(pl->guides);
    free(pl);
}

rp_status rp_status_of(const rp_planner* pl) { return pl->st; }
const char* rp_status_text(const rp_planner* pl) { return pl->text; }

double rp_progress(const rp_planner* pl) {
    if (pl->st == RP_DONE) return 1.0;
    int levels = 1;
    for (double c = pl->p.cell_coarse; c * 0.5 >= pl->p.cell_fine - 1e-9; c *= 0.5) levels++;
    double per = 1.0 / (levels + 1);
    double done = pl->phase ? levels : pl->level;
    double inner = pl->nopen ? 1.0 - (double)pl->pending / (pl->nopen > 0 ? pl->nopen : 1) : 1.0;
    if (inner < 0) inner = 0;
    return (done + 0.9 * inner) * per;
}

int rp_only_height(int id) { return id >= 0 && (id & PROBE_BIT) != 0; }

static int answered(const rp_planner* pl, int id) {
    if (!(id & PROBE_BIT)) return pl->have[id];
    return !isnan(pl->pb[(id & ~PROBE_BIT) - pl->pbase].h);
}

int rp_requests(rp_planner* pl, rp_request* out, int max) {
    int n = 0;
    if (pl->st != RP_SAMPLING || !pl->nopen) return 0;
    /* compact supplied ids away now and then */
    if (pl->pending * 2 < pl->nopen) {
        int k = 0;
        for (int i = 0; i < pl->nopen; i++) if (!answered(pl, pl->open[i])) pl->open[k++] = pl->open[i];
        pl->nopen = k;
        pl->rr = 0;
    }
    for (int scanned = 0; scanned < pl->nopen && n < max; scanned++) {
        if (pl->rr >= pl->nopen) pl->rr = 0;
        int id = pl->open[pl->rr++];
        if (answered(pl, id)) continue;
        out[n].id = id;
        if (id & PROBE_BIT) {
            const probe* q = &pl->pb[(id & ~PROBE_BIT) - pl->pbase];
            const sample* s = &pl->s[q->of];
            out[n].x = s->x + q->dx; out[n].z = s->z + q->dz;
        } else { out[n].x = pl->s[id].x; out[n].z = pl->s[id].z; }
        n++;
    }
    return n;
}

void rp_supply(rp_planner* pl, int id, double height, double soil) {
    if (id < 0) return;
    if (id & PROBE_BIT) {
        int k = (id & ~PROBE_BIT) - pl->pbase;
        if (k < 0 || k >= pl->npb || !isnan(pl->pb[k].h) || isnan(height)) return;
        pl->pb[k].h = height;
    } else {
        if (id >= pl->ns || pl->have[id]) return;
        pl->s[id].h = height;
        pl->soil[id] = soil;
        pl->have[id] = 1;
    }
    if (--pl->pending == 0) {
        pl->nopen = 0; pl->rr = 0;
        if (pl->st == RP_SAMPLING) pl->st = RP_READY;
    }
    set_text(pl);
}

rp_status rp_step(rp_planner* pl) {
    if (pl->st != RP_READY) return pl->st;
    if (pl->checking) {                                   /* the last path was read: what it really costs */
        weigh_links(pl);
        pl->checking = 0;
        for (int i = 1; i < pl->npath; i++) {
            const link* l = pl->path_guess[i] < 0 ? NULL : find_link(pl, pl->path_s[i - 1], pl->path_s[i]);
            if (l) {                                      /* both ways are worked out again */
                int u = pl->path_st[i - 1] / (NDIR + 1), v = pl->path_st[i] / (NDIR + 1), d = pl->path_st[i] % (NDIR + 1);
                work_out(pl, u, d); work_out(pl, v, (d & 8) | ((d + 4) & 7));
            }
            if (l) pl->cand += pl->p.w_earth * 0.5 * (pl->soil[l->u] + pl->soil[l->v]) * l->extra - pl->path_guess[i];
        }
        if (pl->cand < pl->bcost) {
            rp_vec2* p = (rp_vec2*)malloc(sizeof(rp_vec2) * (size_t)pl->npath);
            double* r = (double*)malloc(sizeof(double) * (size_t)pl->npath);
            if (p && r) {
                memcpy(p, pl->path, sizeof(rp_vec2) * (size_t)pl->npath); memcpy(r, pl->path_relief, sizeof(double) * (size_t)pl->npath);
                free(pl->bpath); free(pl->brelief);
                pl->bpath = p; pl->brelief = r; pl->nbpath = pl->npath; pl->bcost = pl->cand;
            } else { free(p); free(r); }
        }
    }
    if (pl->phase) for (int i = 0; i < pl->res.ground_count; i++) pl->res.ground[i].h = pl->pb[(int)pl->res.ground[i].h].h;
    fit_patches(pl);
    if (pl->phase == 0) {
        if (!pl->rounds) choose_spots(pl);
        double cost = DBL_MAX;
        int look = pl->p.check_step > 0 && pl->p.check_rounds >= 1;
        int found = !(look && pl->rounds >= (int)pl->p.check_rounds && pl->bcost < DBL_MAX) && run_astar(pl, &cost);
        if (found) { pl->res.path = pl->path; pl->res.path_count = pl->npath; }
        if (found && look && cost < pl->bcost && read_path(pl)) {
            pl->cand = cost; pl->rounds++; pl->checking = 1;
            pl->st = pl->pending ? RP_SAMPLING : RP_READY;
            set_text(pl);
            return pl->st;
        }
        if (pl->bcost < DBL_MAX && cost >= pl->bcost) {   /* nothing better is left, or enough was read */
            free(pl->path); free(pl->path_relief);
            pl->path = pl->bpath; pl->path_relief = pl->brelief; pl->npath = pl->nbpath; cost = pl->bcost;
            pl->bpath = NULL; pl->brelief = NULL; pl->bcost = DBL_MAX;
            pl->res.path = pl->path; pl->res.path_count = pl->npath;
            found = 1;
        }
        if (!found) {
            pl->st = RP_FAILED;
            snprintf(pl->text, sizeof pl->text, "nenhum caminho no nivel %d", pl->level);
            return pl->st;
        }
        double len = 0;
        for (int i = 0; i + 1 < pl->npath; i++) len += hypot(pl->path[i + 1].x - pl->path[i].x, pl->path[i + 1].z - pl->path[i].z);
        if (pl->level < RP_MAX_LEVELS) {
            rp_level_info* li = &pl->res.level[pl->level];
            li->cell = pl->cell; li->nodes = pl->nnodes; li->path_len = pl->npath; li->cost = cost; li->length = len;
            pl->res.levels = pl->level + 1;
        }
        /* the finer grid saw something the coarse one missed: widen the corridor, redo the level */
        /* (a rise both relative to the last level and bigger than a road a `reexpand` fraction
           longer, so the jitter's small variations do not trigger it) */
        double ab = hypot(pl->b.x - pl->a.x, pl->b.z - pl->a.z);
        double floor_rise = pl->p.reexpand * ab * fmax(pl->p.w_dist, 0.2);
        if (pl->level > 0 && pl->p.reexpand > 0 && pl->reexpanded < pl->p.max_reexpand &&
            cost > pl->prev_cost * (1.0 + pl->p.reexpand) && cost - pl->prev_cost > floor_rise) {
            pl->reexpanded++;
            pl->corr_mult *= 2.0;
            pl->res.reexpansions++;
            build_level(pl);
            set_text(pl);
            return pl->st;
        }
        pl->corr_mult = 1.0;
        pl->reexpanded = 0;   /* each level gets its own tries */
        accept_path(pl);
        pl->res.cost = cost;
        pl->res.path = pl->path; pl->res.path_count = pl->npath;

        int converged = pl->level >= 2 && pl->p.stop_rel > 0 &&
                        fabs(cost - pl->prev_cost) <= pl->p.stop_rel * pl->prev_cost;
        pl->prev_cost = cost;
        if (pl->cell * 0.5 < pl->p.cell_fine - 1e-9 || converged || pl->level + 1 >= RP_MAX_LEVELS) {
            free_level(pl);
            pl->phase = 1;
            build_stations(pl);
        } else {
            pl->level++;
            pl->cell *= 0.5;
            build_level(pl);
        }
    } else {
        finish(pl);
    }
    set_text(pl);
    return pl->st;
}

const rp_result* rp_get_result(const rp_planner* pl) { return &pl->res; }

int rp_samples(const rp_planner* pl, const double** xyzh) {
    *xyzh = (const double*)pl->s;
    return pl->ns;
}

/* ================================================================== route */
#define RP_SEG_SHIFT 24                 /* request id = segment (mod 128: only one is open) << 24 | local id */
#define SEG_TAG(k) ((k) & 127)

#define MAX_TRIES 3
#define MAX_SPOTS 12                    /* spots without dirt marked after each try */

struct rp_route {
    rp_params p;
    rp_vec2* pts; int npts;            /* A, vias..., B */
    double* high;                      /* the height wanted at each of them, NAN = the ground's */
    rp_guide* guides; int ng;
    rp_planner** seg; int nseg, cur;
    /* other paths, when dirt is missing on the way: the spots without dirt get dearer and the search runs again */
    int tries; int nuser;              /* guides[nuser..ng) are those spots */
    rp_result best; double best_score;
    rp_status st;
    rp_result res;
    char text[200];
};

static void route_text(rp_route* r) {
    if (r->st == RP_DONE)
        snprintf(r->text, sizeof r->text, "pronto: %.0f m, corte %.0f m3, aterro %.0f m3", r->res.length, r->res.cut, r->res.fill);
    else if (r->cur < r->nseg && r->seg[r->cur]) {
        if (r->tries > 1) snprintf(r->text, sizeof r->text, "buscando caminho melhor (%d de %d): %s", r->tries, MAX_TRIES, rp_status_text(r->seg[r->cur]));
        else if (r->nseg > 1) snprintf(r->text, sizeof r->text, "trecho %d/%d: %s", r->cur + 1, r->nseg, rp_status_text(r->seg[r->cur]));
        else snprintf(r->text, sizeof r->text, "%s", rp_status_text(r->seg[r->cur]));
    }
}

static int route_open_segment(rp_route* r) {
    rp_params p = r->p;
    p.seed = r->p.seed + (uint64_t)r->cur * 1000003ull;
    p.fix_start = !isnan(p.h_start = r->high[r->cur]);
    p.fix_end = !isnan(p.h_end = r->high[r->cur + 1]);
    r->seg[r->cur] = rp_create_guided(&p, r->pts[r->cur], r->pts[r->cur + 1], r->guides, r->ng);
    if (!r->seg[r->cur]) { r->st = RP_FAILED; snprintf(r->text, sizeof r->text, "sem memoria"); return 0; }
    r->st = rp_status_of(r->seg[r->cur]);
    route_text(r);
    return 1;
}

rp_route* rp_route_create(const rp_params* p, rp_vec2 a, rp_vec2 b, const rp_guide* g, int ng) {
    rp_route* r = (rp_route*)calloc(1, sizeof *r);
    if (!r) return NULL;
    r->p = *p;
    int nvia = 0;
    for (int i = 0; i < ng; i++) nvia += g[i].kind == RP_GUIDE_VIA;
    r->pts = (rp_vec2*)malloc(sizeof(rp_vec2) * (size_t)(nvia + 2));
    r->high = (double*)malloc(sizeof(double) * (size_t)(nvia + 2));
    r->guides = (rp_guide*)malloc(sizeof(rp_guide) * (size_t)(ng + MAX_TRIES * MAX_SPOTS));
    r->seg = (rp_planner**)calloc((size_t)(nvia + 1), sizeof(rp_planner*));
    if (!r->pts || !r->high || !r->guides || !r->seg) { rp_route_destroy(r); return NULL; }
    if (ng) memcpy(r->guides, g, sizeof(rp_guide) * (size_t)ng);
    r->ng = r->nuser = ng;
    r->tries = 1;
    r->high[0] = p->fix_start ? p->h_start : NAN;
    r->pts[r->npts++] = a;
    for (int i = 0; i < ng; i++) if (g[i].kind == RP_GUIDE_VIA) { rp_vec2 v = { g[i].x, g[i].z }; r->high[r->npts] = g[i].fixed ? g[i].height : NAN; r->pts[r->npts++] = v; }
    r->high[r->npts] = p->fix_end ? p->h_end : NAN;
    r->pts[r->npts++] = b;
    r->nseg = r->npts - 1;
    route_open_segment(r);
    return r;
}

void rp_route_destroy(rp_route* r) {
    if (!r) return;
    if (r->seg) for (int i = 0; i < r->nseg; i++) rp_destroy(r->seg[i]);
    free(r->seg); free(r->pts); free(r->high); free(r->guides);
    free(r->res.path); free(r->res.stakes); free(r->res.ground);
    free(r->best.path); free(r->best.stakes); free(r->best.ground);
    free(r);
}

rp_status rp_route_status(const rp_route* r) { return r->st; }
const char* rp_route_text(const rp_route* r) { return r->text; }
int rp_route_segments(const rp_route* r) {
    int n = 0;
    for (int i = 0; i < r->nseg; i++) n += r->seg[i] != NULL;
    return n;
}
const rp_planner* rp_route_segment(const rp_route* r, int i) { return i >= 0 && i < r->nseg ? r->seg[i] : NULL; }

double rp_route_progress(const rp_route* r) {
    if (r->st == RP_DONE) return 1.0;
    double inner = r->cur < r->nseg && r->seg[r->cur] ? rp_progress(r->seg[r->cur]) : 0;
    double x = (r->cur + inner) / r->nseg;
    if (r->p.w_haul <= 0 && r->p.depth_max <= 0) return x;
    return r->tries == 1 ? 0.6 * x : 0.6 + 0.4 * (r->tries - 2 + x) / (MAX_TRIES - 1);
}

int rp_route_requests(rp_route* r, rp_request* out, int max) {
    if (r->st != RP_SAMPLING || r->cur >= r->nseg) return 0;
    int n = rp_requests(r->seg[r->cur], out, max);
    for (int i = 0; i < n; i++) out[i].id |= SEG_TAG(r->cur) << RP_SEG_SHIFT;
    return n;
}

void rp_route_supply(rp_route* r, int id, double height, double soil) {
    int seg = r->cur;
    if (id < 0 || seg >= r->nseg || id >> RP_SEG_SHIFT != SEG_TAG(seg)) return;
    rp_supply(r->seg[seg], id & ((1 << RP_SEG_SHIFT) - 1), height, soil);
    r->st = rp_status_of(r->seg[seg]);
    route_text(r);
}

static void route_join(rp_route* r) {
    rp_result* o = &r->res;
    int np = 0, ns = 0, ng = 0;
    for (int i = 0; i < r->nseg; i++) {
        const rp_result* q = rp_get_result(r->seg[i]);
        np += q->path_count; ns += q->stake_count; ng += q->ground_count;
    }
    o->path = (rp_vec2*)malloc(sizeof(rp_vec2) * (size_t)np);
    o->stakes = (rp_stake*)malloc(sizeof(rp_stake) * (size_t)ns);
    o->ground = (rp_ground*)malloc(sizeof(rp_ground) * (size_t)(ng + 1));
    if (!o->path || !o->stakes || !o->ground) { r->st = RP_FAILED; return; }
    double ch0 = 0;
    for (int i = 0; i < r->nseg; i++) {
        const rp_result* q = rp_get_result(r->seg[i]);
        for (int k = i ? 1 : 0; k < q->path_count; k++) o->path[o->path_count++] = q->path[k];   /* skip the shared via */
        for (int k = i ? 1 : 0; k < q->stake_count; k++) {
            rp_stake s = q->stakes[k];
            s.station += ch0;
            o->stakes[o->stake_count++] = s;
        }
        for (int k = 0; k < q->ground_count; k++) { rp_ground g = q->ground[k]; g.station += ch0; o->ground[o->ground_count++] = g; }
        ch0 += q->length;
        o->length += q->length; o->cut += q->cut; o->fill += q->fill; o->side += q->side; o->cost += q->cost;
        o->samples += q->samples; o->reexpansions += q->reexpansions;
        if (q->max_grade > o->max_grade) o->max_grade = q->max_grade;
        if (q->radius > 0 && (o->radius <= 0 || q->radius < o->radius)) o->radius = q->radius;
        if (i == 0) { o->levels = q->levels; memcpy(o->level, q->level, sizeof o->level); }
    }
}

/* what the marked spots added to the cost of the accepted paths: left out when two tries are compared */
static double spots_cost(const rp_route* r) {
    double c = 0;
    for (int s = 0; s < r->nseg; s++) {
        const rp_planner* pl = r->seg[s];
        for (int i = 0; i + 1 < pl->ncpath; i++) {
            rp_vec2 a = pl->cpath[i], b = pl->cpath[i + 1];
            double len = hypot(b.x - a.x, b.z - a.z);
            for (int k = r->nuser; k < r->ng; k++) {
                const rp_guide* g = &r->guides[k];
                double d = hypot(0.5 * (a.x + b.x) - g->x, 0.5 * (a.z + b.z) - g->z);
                if (d < g->radius) c += g->strength * len * (1.0 - d / g->radius);
            }
        }
    }
    return c;
}

/* the grade of the whole road (the dirt goes on past a via) and its totals; score: lower is better */
static int route_haul(rp_route* r, int reverse, double* score) {
    rp_result* o = &r->res;
    int n = o->stake_count;
    double* buf = (double*)malloc(sizeof(double) * (size_t)n * 7);
    if (!buf || n < 2) { free(buf); return n < 2; }
    double *t = buf, *g = buf + n, *w = buf + 2 * n, *gap = buf + 3 * n, *fix = buf + 4 * n, *fw = buf + 5 * n, *mean = buf + 6 * n, cost = 0;
    ground_at_stakes(o, fw, mean);
    const rp_stake* s = o->stakes;
    for (int i = 0; i < n; i++) {
        int k = reverse ? n - 1 - i : i;
        t[i] = mean[k]; g[i] = s[k].grade;
        double before = k > 0 ? s[k].station - s[k - 1].station : 0, after = k + 1 < n ? s[k + 1].station - s[k].station : 0;
        w[i] = fw[k];                                     /* the road each stake stands for */
        gap[i] = reverse ? before : after;                /* the dirt missing here is missing until the next stake */
        fix[i] = NAN;
        for (int p = 0; p < r->npts; p++) {
            int at = p == 0 ? k == 0 : p + 1 == r->npts ? k == n - 1 : hypot(s[k].x - r->pts[p].x, s[k].z - r->pts[p].z) < 1e-6;
            if (at) fix[i] = isnan(r->high[p]) ? s[k].terrain : r->high[p];
        }
    }
    double haul = r->p.w_haul;
    int ok = (haul <= 0 && r->p.depth_max <= 0) || fit_haul(t, w, gap, fix, n, r->p.grade_max, r->p.grade_step, haul, r->p.depth_max, r->p.fix_tol, g, &cost);
    double spare = 0, missing = 0;
    for (int i = 0; i < n; i++) { spare += w[i] * (t[i] - g[i]) * r->p.road_width; missing = fmax(missing, -spare); }
    if (reverse) o->missing_back = missing;
    else if (ok) {
        o->missing = missing;
        o->max_grade = 0;
        for (int i = 0; i < n; i++) {
            o->stakes[i].grade = g[i];
            if (fabs(g[i] - fix[i]) > o->off_mark) { o->off_mark = fabs(g[i] - fix[i]); o->off_at = i; }   /* false for a NAN */
            if (i && gap[i - 1] > 1e-6) o->max_grade = fmax(o->max_grade, fabs(g[i] - g[i - 1]) / gap[i - 1]);
        }
        cost += add_up(o, fw, mean, r->p.road_width, r->p.depth_max);   /* the bumps between the stakes, too */
        for (int i = 0; i < n; i++) cost -= w[i] * depth_cost(t[i] - g[i], r->p.depth_max);
        o->cost -= spots_cost(r);
        *score = o->cost + r->p.w_earth * cost;
    }
    free(buf);
    return ok;
}

/* a stake deeper than the limit (and 10 cm: the rest is the ground's own roughness) */
static int too_deep(const rp_route* r, const rp_stake* s) {
    return r->p.depth_max > 0 && fabs(s->worst) > r->p.depth_max + 0.1;
}

/* marks where the dirt is missing or the cut is too deep, so that the next try looks for another way; returns how many spots */
static int mark_spots(rp_route* r) {
    const rp_result* o = &r->res;
    double radius = 1.5 * r->p.cell_coarse;
    int first = r->ng;
    for (int i = 0; i < o->stake_count && r->ng - first < MAX_SPOTS; i++) {
        const rp_stake* s = &o->stakes[i];
        int lacks = r->p.w_haul > 0 && s->spare < 0 && s->delta > 0.1;
        if (!lacks && !too_deep(r, s)) continue;
        int near_one = 0;
        for (int k = first; k < r->ng; k++) near_one |= hypot(r->guides[k].x - s->x, r->guides[k].z - s->z) < 0.5 * radius;
        if (near_one) continue;
        rp_guide g = { RP_GUIDE_AVOID, s->x, s->z, radius, r->p.w_dist + r->p.w_earth };
        r->guides[r->ng++] = g;
    }
    return r->ng - first;
}

/* every segment is done: keep the best road so far; 1 = another try was opened */
static int route_finish(rp_route* r) {
    double score = 0;
    route_join(r);
    if (r->st == RP_FAILED) return 0;
    if (!route_haul(r, 0, &score)) { r->st = RP_FAILED; snprintf(r->text, sizeof r->text, "sem memoria"); return 0; }
    double little = 0.1 * r->p.station_spacing * r->p.road_width;   /* 10 cm of dirt on one stake's stretch */
    int wrong = r->p.w_haul > 0 && r->res.missing > little;
    for (int i = 0; i < r->res.stake_count && !wrong; i++) wrong = too_deep(r, &r->res.stakes[i]);
    if (r->res.off_mark > r->p.fix_tol + 0.05) wrong = 1;          /* a fixed height out of reach */
    int again = wrong && r->tries < MAX_TRIES && mark_spots(r) > 0;
    int samples = r->res.samples + r->best.samples, reexp = r->res.reexpansions + r->best.reexpansions;
    if (!r->best.stakes || score < r->best_score) {
        free(r->best.path); free(r->best.stakes); free(r->best.ground);
        r->best = r->res; r->best_score = score;
    } else { free(r->res.path); free(r->res.stakes); free(r->res.ground); }
    memset(&r->res, 0, sizeof r->res);
    r->best.samples = samples; r->best.reexpansions = reexp;
    if (again) {
        for (int i = 0; i < r->nseg; i++) { rp_destroy(r->seg[i]); r->seg[i] = NULL; }
        r->tries++; r->cur = 0;
        return route_open_segment(r);
    }
    r->res = r->best; r->res.tries = r->tries;
    memset(&r->best, 0, sizeof r->best);
    r->res.missing_back = r->res.missing;
    if (r->p.w_haul > 0 && r->res.missing > little) route_haul(r, 1, &score);
    r->st = RP_DONE;
    return 0;
}

rp_status rp_route_step(rp_route* r) {
    if (r->st != RP_READY || r->cur >= r->nseg) return r->st;
    rp_status s = rp_step(r->seg[r->cur]);
    if (s == RP_FAILED) {
        r->st = RP_FAILED;
        snprintf(r->text, sizeof r->text, "trecho %d/%d: %s", r->cur + 1, r->nseg, rp_status_text(r->seg[r->cur]));
        if (r->best.stakes) {          /* a later try failed: the road already found stands */
            r->res = r->best; r->res.tries = r->tries; r->res.missing_back = r->res.missing;
            memset(&r->best, 0, sizeof r->best);
            r->st = RP_DONE;
            route_text(r);
        }
        return r->st;
    }
    if (s == RP_DONE) {
        if (r->cur + 1 < r->nseg) { r->cur++; route_open_segment(r); return r->st; }
        if (route_finish(r) || r->st == RP_FAILED) return r->st;
    } else r->st = s;
    route_text(r);
    return r->st;
}

const rp_result* rp_route_result(const rp_route* r) {
    if (r->st == RP_DONE) return &r->res;
    return r->cur < r->nseg && r->seg[r->cur] ? rp_get_result(r->seg[r->cur]) : &r->res;
}
