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

struct rp_planner {
    rp_params p;
    rp_vec2 a, b;
    rp_status st;
    char text[160];
    uint64_t rng;

    /* samples */
    sample* s; double* soil; unsigned char* have; int ns, scap, soilcap, havecap;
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
    int start_node, goal_node;

    /* path of the last level searched */
    rp_vec2* path; double* path_relief; int npath;
    /* accepted path the corridor is built around, and its cost */
    rp_vec2* cpath; double* crelief; int ncpath;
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
    int id = pl->ns++;
    pl->s[id].x = x; pl->s[id].z = z; pl->s[id].h = 0; pl->s[id].level = pl->phase ? -1 : pl->level;
    pl->soil[id] = 1.0; pl->have[id] = 0;
    int* op = (int*)grow(pl->open, &pl->opencap, pl->nopen + 1, sizeof(int));
    if (!op) return -1;
    pl->open = op; pl->open[pl->nopen++] = id;
    pl->pending++;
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
    p->grade_ideal = 0.06;
    p->grade_max = 0.12;
    p->road_width = 6.0;
    p->cell_coarse = 32.0;
    p->cell_fine = 4.0;
    p->corridor = 2.5;
    p->margin = 0.35;
    p->jitter = 0.8;
    p->relief_widen = 4.0;
    p->stop_rel = 0.0;   /* off: always refine down to cell_fine */
    p->reexpand = 0.25;
    p->max_reexpand = 4;
    p->station_spacing = 20.0;
    p->grade_step = 0.05;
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
    if (!pl->node_sample || !pl->node_cell) { free(active); pl->st = RP_FAILED; snprintf(pl->text, sizeof pl->text, "sem memoria"); return; }

    double j = pl->p.jitter;
    double reuse = cell * 0.25; /* an older sample this close stands in for the new one */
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
            int sid = sample_at(pl, x, z, (c == scell || c == ecell) ? 0.01 : reuse);
            if (sid < 0) { free(active); pl->st = RP_FAILED; snprintf(pl->text, sizeof pl->text, "sem memoria"); return; }
            pl->node_sample[n] = sid;
            pl->node_cell[n] = (int)c;
            pl->grid_node[c] = n;
            pl->nnodes++;
        }
    free(active);
    pl->st = pl->pending ? RP_SAMPLING : RP_READY;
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

/* cost of one step u -> v, arriving with direction d, after direction pd (-1: none) */
static double edge_cost(const rp_planner* pl, const sample* su, const sample* sv, double soil_u, double soil_v,
                        int d, int pd, double* out_len) {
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
    if (excess > 0) {
        double ramp = fmax(len, excess / p->grade_max);
        double vol = 0.5 * excess * ramp * p->road_width;
        c += p->w_earth * soil * vol / p->road_width;
    }

    /* grade discomfort between ideal and max */
    if (s > p->grade_ideal && p->grade_max > p->grade_ideal) {
        double t = (fmin(s, p->grade_max) - p->grade_ideal) / (p->grade_max - p->grade_ideal);
        c += p->w_grade * len * t * t;
    }

    /* curvature: change of direction, in units of 45 degrees, squared, times one cell */
    if (pd >= 0) {
        double a = fabs(dir_angle(d) - dir_angle(pd));
        if (a > M_PI) a = 2 * M_PI - a;
        double q = a / (M_PI / 4);
        c += p->w_curve * pl->cell * q * q;
    }

    /* bad ground (rock, mud): extra per metre */
    if (soil > 1.0) c += p->w_soil * len * (soil - 1.0);

    if (pl->ng) c = guide_adjust(pl, c, 0.5 * (su->x + sv->x), 0.5 * (su->z + sv->z), len);

    if (out_len) *out_len = len;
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

static int run_astar(rp_planner* pl, double* out_cost) {
    int nst = pl->nnodes * (NDIR + 1);
    double* g = (double*)malloc(sizeof(double) * (size_t)nst);
    int* parent = (int*)malloc(sizeof(int) * (size_t)nst);
    unsigned char* closed = (unsigned char*)calloc((size_t)nst, 1);
    heap h = { 0 };
    int found = -1;
    if (!g || !parent || !closed) goto out;
    for (int i = 0; i < nst; i++) { g[i] = DBL_MAX; parent[i] = -1; }

    const sample* goal = &pl->s[pl->node_sample[pl->goal_node]];
    int s0 = pl->start_node * (NDIR + 1) + NDIR;
    g[s0] = 0;
    {
        const sample* st = &pl->s[pl->node_sample[pl->start_node]];
        heap_push(&h, pl->hscale * hypot(goal->x - st->x, goal->z - st->z), s0);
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
        int cell = pl->node_cell[node];
        int gx = cell % pl->gw, gz = cell / pl->gw;
        const sample* su = &pl->s[pl->node_sample[node]];
        double soil_u = pl->soil[pl->node_sample[node]];
        for (int d = 0; d < NDIR; d++) {
            int nx = gx + DX[d], nz = gz + DZ[d];
            if (nx < 0 || nz < 0 || nx >= pl->gw || nz >= pl->gh) continue;
            int v = pl->grid_node[(size_t)nz * pl->gw + nx];
            if (v < 0) continue;
            int sv_id = pl->node_sample[v];
            const sample* sv = &pl->s[sv_id];
            if (pl->ng && v != pl->goal_node &&
                (forbidden_at(pl, sv->x, sv->z) || forbidden_at(pl, 0.5 * (su->x + sv->x), 0.5 * (su->z + sv->z))))
                continue;
            double c = edge_cost(pl, su, sv, soil_u, pl->soil[sv_id], d, pd, NULL);
            c += crossing_cost(pl, gx, gz, d, su, sv);
            int ns = v * (NDIR + 1) + d;
            double ng = g[st] + c;
            if (ng < g[ns] && !closed[ns]) {
                g[ns] = ng;
                parent[ns] = st;
                double hcost = pl->hscale * hypot(goal->x - sv->x, goal->z - sv->z);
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
        if (!path || !rel) { free(path); free(rel); found = -1; goto out; }
        int i = n - 1;
        for (int st = found; st >= 0; st = parent[st], i--) {
            int node = st / (NDIR + 1);
            const sample* sm = &pl->s[pl->node_sample[node]];
            path[i].x = sm->x; path[i].z = sm->z;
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
        free(pl->path); free(pl->path_relief);
        pl->path = path; pl->path_relief = rel; pl->npath = n;
        *out_cost = g[found];
    }
out:
    free(g); free(parent); free(closed); free(h.a);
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
int rp_fit_grade(const double* t, int n, double max_rise, double step, double* grade) {
    if (n <= 0) return 0;
    if (n == 1) { grade[0] = t[0]; return 1; }
    double lo = t[0], hi = t[0];
    for (int i = 1; i < n; i++) { if (t[i] < lo) lo = t[i]; if (t[i] > hi) hi = t[i]; }
    if (step <= 0) step = 0.05;
    int B = (int)ceil((hi - lo) / step) + 1;
    if (B > 4000) { step = (hi - lo) / 3999.0; B = 4000; }
    if (B < 1) B = 1;
    int k = (int)floor(max_rise / step + 1e-9);
    if (k < 0) k = 0;

    double* prev = (double*)malloc(sizeof(double) * (size_t)B);
    double* cur = (double*)malloc(sizeof(double) * (size_t)B);
    int* arg = (int*)malloc(sizeof(int) * (size_t)B * (size_t)n);
    int* dq = (int*)malloc(sizeof(int) * (size_t)B);
    if (!prev || !cur || !arg || !dq) { free(prev); free(cur); free(arg); free(dq); return 0; }

    int b0 = (int)floor((t[0] - lo) / step + 0.5);
    for (int b = 0; b < B; b++) { prev[b] = DBL_MAX; arg[b] = -1; }
    prev[b0] = 0;

    for (int i = 1; i < n; i++) {
        /* sliding window minimum of prev over [b-k, b+k] */
        int head = 0, tail = 0, nexti = 0;
        for (int b = 0; b < B; b++) {
            int hiw = b + k < B - 1 ? b + k : B - 1;
            while (nexti <= hiw) {
                while (tail > head && prev[dq[tail - 1]] >= prev[nexti]) tail--;
                dq[tail++] = nexti++;
            }
            while (dq[head] < b - k) head++;
            int m = dq[head];
            double val = lo + b * step;
            cur[b] = prev[m] == DBL_MAX ? DBL_MAX : prev[m] + fabs(val - t[i]);
            arg[(size_t)i * B + b] = m;
        }
        double* sw = prev; prev = cur; cur = sw;
    }

    /* end at the terrain if reachable, else at the cheapest reachable height */
    int be = (int)floor((t[n - 1] - lo) / step + 0.5);
    if (prev[be] == DBL_MAX) {
        double best = DBL_MAX;
        for (int b = 0; b < B; b++) if (prev[b] < best) { best = prev[b]; be = b; }
    }
    for (int i = n - 1; i >= 0; i--) {
        grade[i] = lo + be * step;
        if (i) be = arg[(size_t)i * B + be];
    }
    free(prev); free(cur); free(arg); free(dq);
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
    }
}

static void build_stations(rp_planner* pl) {
    smooth_path(pl, 2);
    double total = 0;
    for (int i = 0; i + 1 < pl->npath; i++) total += hypot(pl->path[i + 1].x - pl->path[i].x, pl->path[i + 1].z - pl->path[i].z);
    double sp = pl->p.station_spacing > 0.5 ? pl->p.station_spacing : 0.5;
    int n = (int)floor(total / sp) + 2;
    pl->st_pos = (rp_vec2*)malloc(sizeof(rp_vec2) * (size_t)n);
    pl->st_ch = (double*)malloc(sizeof(double) * (size_t)n);
    pl->st_sample = (int*)malloc(sizeof(int) * (size_t)n);
    if (!pl->st_pos || !pl->st_ch || !pl->st_sample) { pl->st = RP_FAILED; return; }
    int seg = 0; double seg_start = 0;
    pl->nst = 0;
    for (int k = 0; k < n; k++) {
        double ch = k == n - 1 ? total : k * sp;
        if (k == n - 1 && n >= 2 && total - (n - 2) * sp < 1e-6) break; /* last stake already at the end */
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
    pl->st = pl->pending ? RP_SAMPLING : RP_READY;
}

static void finish(rp_planner* pl) {
    rp_result* r = &pl->res;
    int n = pl->nst;
    double* t = (double*)malloc(sizeof(double) * (size_t)n);
    double* gl = (double*)malloc(sizeof(double) * (size_t)n);
    r->stakes = (rp_stake*)malloc(sizeof(rp_stake) * (size_t)n);
    if (!t || !gl || !r->stakes) { free(t); free(gl); pl->st = RP_FAILED; return; }
    for (int i = 0; i < n; i++) t[i] = pl->s[pl->st_sample[i]].h;
    /* stations are evenly spaced except maybe the last gap; use the regular spacing for the rise */
    double rise = pl->p.grade_max * pl->p.station_spacing;
    if (!rp_fit_grade(t, n, rise, pl->p.grade_step, gl)) { free(t); free(gl); pl->st = RP_FAILED; return; }
    r->stake_count = n;
    r->cut = r->fill = r->max_grade = 0;
    for (int i = 0; i < n; i++) {
        rp_stake* s = &r->stakes[i];
        s->station = pl->st_ch[i];
        s->x = pl->st_pos[i].x; s->z = pl->st_pos[i].z;
        s->terrain = t[i]; s->grade = gl[i]; s->delta = gl[i] - t[i];
        /* each stake stands for half the gap on each side */
        double before = i > 0 ? pl->st_ch[i] - pl->st_ch[i - 1] : 0;
        double after = i + 1 < n ? pl->st_ch[i + 1] - pl->st_ch[i] : 0;
        double vol = fabs(s->delta) * pl->p.road_width * 0.5 * (before + after);
        if (s->delta > 0) r->fill += vol; else r->cut += vol;
        if (i > 0 && before > 1e-6) {
            double g = fabs(gl[i] - gl[i - 1]) / before;
            if (g > r->max_grade) r->max_grade = g;
        }
    }
    free(t); free(gl);
    r->path = pl->path; r->path_count = pl->npath;
    r->length = n ? pl->st_ch[n - 1] : 0;
    r->samples = pl->ns;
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
    free(pl->s); free(pl->soil); free(pl->have); free(pl->open); free(pl->hash);
    free(pl->path); free(pl->path_relief); free(pl->cpath); free(pl->crelief);
    free(pl->st_pos); free(pl->st_ch); free(pl->st_sample);
    free(pl->res.stakes);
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

int rp_requests(rp_planner* pl, rp_request* out, int max) {
    int n = 0;
    if (pl->st != RP_SAMPLING || !pl->nopen) return 0;
    /* compact supplied ids away now and then */
    if (pl->pending * 2 < pl->nopen) {
        int k = 0;
        for (int i = 0; i < pl->nopen; i++) if (!pl->have[pl->open[i]]) pl->open[k++] = pl->open[i];
        pl->nopen = k;
        pl->rr = 0;
    }
    for (int scanned = 0; scanned < pl->nopen && n < max; scanned++) {
        if (pl->rr >= pl->nopen) pl->rr = 0;
        int id = pl->open[pl->rr++];
        if (pl->have[id]) continue;
        out[n].id = id; out[n].x = pl->s[id].x; out[n].z = pl->s[id].z;
        n++;
    }
    return n;
}

void rp_supply(rp_planner* pl, int id, double height, double soil) {
    if (id < 0 || id >= pl->ns || pl->have[id]) return;
    pl->s[id].h = height;
    pl->soil[id] = soil;
    pl->have[id] = 1;
    if (--pl->pending == 0) {
        pl->nopen = 0; pl->rr = 0;
        if (pl->st == RP_SAMPLING) pl->st = RP_READY;
    }
    set_text(pl);
}

rp_status rp_step(rp_planner* pl) {
    if (pl->st != RP_READY) return pl->st;
    if (pl->phase == 0) {
        double cost = 0;
        if (!run_astar(pl, &cost)) {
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
#define RP_SEG_SHIFT 22                 /* request id = segment << 22 | local id (4M samples a segment) */

struct rp_route {
    rp_params p;
    rp_vec2* pts; int npts;            /* A, vias..., B */
    rp_guide* guides; int ng;
    rp_planner** seg; int nseg, cur;
    rp_status st;
    rp_result res;
    char text[200];
};

static void route_text(rp_route* r) {
    if (r->st == RP_DONE)
        snprintf(r->text, sizeof r->text, "pronto: %.0f m, corte %.0f m3, aterro %.0f m3", r->res.length, r->res.cut, r->res.fill);
    else if (r->cur < r->nseg && r->seg[r->cur]) {
        if (r->nseg > 1) snprintf(r->text, sizeof r->text, "trecho %d/%d: %s", r->cur + 1, r->nseg, rp_status_text(r->seg[r->cur]));
        else snprintf(r->text, sizeof r->text, "%s", rp_status_text(r->seg[r->cur]));
    }
}

static int route_open_segment(rp_route* r) {
    rp_params p = r->p;
    p.seed = r->p.seed + (uint64_t)r->cur * 1000003ull;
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
    r->guides = ng ? (rp_guide*)malloc(sizeof(rp_guide) * (size_t)ng) : NULL;
    r->seg = (rp_planner**)calloc((size_t)(nvia + 1), sizeof(rp_planner*));
    if (!r->pts || (ng && !r->guides) || !r->seg) { rp_route_destroy(r); return NULL; }
    if (ng) memcpy(r->guides, g, sizeof(rp_guide) * (size_t)ng);
    r->ng = ng;
    r->pts[r->npts++] = a;
    for (int i = 0; i < ng; i++) if (g[i].kind == RP_GUIDE_VIA) { rp_vec2 v = { g[i].x, g[i].z }; r->pts[r->npts++] = v; }
    r->pts[r->npts++] = b;
    r->nseg = r->npts - 1;
    route_open_segment(r);
    return r;
}

void rp_route_destroy(rp_route* r) {
    if (!r) return;
    if (r->seg) for (int i = 0; i < r->nseg; i++) rp_destroy(r->seg[i]);
    free(r->seg); free(r->pts); free(r->guides);
    free(r->res.path); free(r->res.stakes);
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
    return (r->cur + inner) / r->nseg;
}

int rp_route_requests(rp_route* r, rp_request* out, int max) {
    if (r->st != RP_SAMPLING || r->cur >= r->nseg) return 0;
    int n = rp_requests(r->seg[r->cur], out, max);
    for (int i = 0; i < n; i++) out[i].id |= r->cur << RP_SEG_SHIFT;
    return n;
}

void rp_route_supply(rp_route* r, int id, double height, double soil) {
    int seg = id >> RP_SEG_SHIFT;
    if (seg != r->cur || r->cur >= r->nseg) return;
    rp_supply(r->seg[seg], id & ((1 << RP_SEG_SHIFT) - 1), height, soil);
    r->st = rp_status_of(r->seg[seg]);
    route_text(r);
}

static void route_join(rp_route* r) {
    rp_result* o = &r->res;
    int np = 0, ns = 0;
    for (int i = 0; i < r->nseg; i++) {
        const rp_result* q = rp_get_result(r->seg[i]);
        np += q->path_count; ns += q->stake_count;
    }
    o->path = (rp_vec2*)malloc(sizeof(rp_vec2) * (size_t)np);
    o->stakes = (rp_stake*)malloc(sizeof(rp_stake) * (size_t)ns);
    if (!o->path || !o->stakes) { r->st = RP_FAILED; return; }
    double ch0 = 0;
    for (int i = 0; i < r->nseg; i++) {
        const rp_result* q = rp_get_result(r->seg[i]);
        for (int k = i ? 1 : 0; k < q->path_count; k++) o->path[o->path_count++] = q->path[k];   /* skip the shared via */
        for (int k = i ? 1 : 0; k < q->stake_count; k++) {
            rp_stake s = q->stakes[k];
            s.station += ch0;
            o->stakes[o->stake_count++] = s;
        }
        ch0 += q->length;
        o->length += q->length; o->cut += q->cut; o->fill += q->fill; o->cost += q->cost;
        o->samples += q->samples; o->reexpansions += q->reexpansions;
        if (q->max_grade > o->max_grade) o->max_grade = q->max_grade;
        if (i == 0) { o->levels = q->levels; memcpy(o->level, q->level, sizeof o->level); }
    }
}

rp_status rp_route_step(rp_route* r) {
    if (r->st != RP_READY || r->cur >= r->nseg) return r->st;
    rp_status s = rp_step(r->seg[r->cur]);
    if (s == RP_FAILED) {
        r->st = RP_FAILED;
        snprintf(r->text, sizeof r->text, "trecho %d/%d: %s", r->cur + 1, r->nseg, rp_status_text(r->seg[r->cur]));
        return r->st;
    }
    if (s == RP_DONE) {
        if (r->cur + 1 < r->nseg) { r->cur++; route_open_segment(r); return r->st; }
        route_join(r);
        if (r->st != RP_FAILED) r->st = RP_DONE;
    } else r->st = s;
    route_text(r);
    return r->st;
}

const rp_result* rp_route_result(const rp_route* r) {
    if (r->st == RP_DONE) return &r->res;
    return r->cur < r->nseg && r->seg[r->cur] ? rp_get_result(r->seg[r->cur]) : &r->res;
}
