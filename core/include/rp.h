/* rp.h - Road Planner core: a game-agnostic road layout planner.
 *
 * The planner never reads the terrain itself. It asks for heights through a request queue
 * (rp_requests / rp_supply), so the same code runs in the offline simulator (heights from a
 * synthetic function) and in the game (heights from Luau's terrain.height, one batch per tick).
 *
 * Flow (see docs/amostragem.md and docs/custo.md):
 *   level 0: coarse jittered grid over the area between A and B  -> weighted A*
 *   level n: finer grid (cell / 2) only inside a corridor around the previous path -> A* again
 *   stop:    cell <= cell_fine, or the path cost changed less than stop_rel
 *   grade:   stations every station_spacing along the path, heights requested, then a DP fits
 *            the vertical alignment (min cut + fill under the max grade).
 *
 * Usage:
 *   rp_params p; rp_params_default(&p);
 *   rp_planner* pl = rp_create(&p, a, b);
 *   while (rp_status_of(pl) != RP_DONE && != RP_FAILED) {
 *       n = rp_requests(pl, req, 256);           // points that need a height
 *       for each: rp_supply(pl, req[i].id, height(req[i].x, req[i].z), soil_factor);
 *       rp_step(pl);                             // computes when every height is in
 *   }
 *   const rp_result* r = rp_get_result(pl);
 *   rp_destroy(pl);
 */
#ifndef RP_H
#define RP_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct { double x, z; } rp_vec2;

typedef struct rp_params {
    /* --- weights of the cost function (all >= 0) --- */
    double w_dist;        /* length of the road                                   */
    double w_earth;       /* cut + fill volume (normalised, see docs/custo.md)    */
    double w_grade;       /* grades above grade_ideal                             */
    double w_curve;       /* change of direction between steps                    */
    double w_soil;        /* soil factor supplied with each height (rock, mud)    */

    double w_haul;        /* dirt is pushed forward, from the start to the end: how much it matters that
                             what was cut so far covers what was filled so far (0 = ignore, 1 = default).
                             Used by rp_route only, see docs/custo.md                */

    /* --- road geometry --- */
    double grade_ideal;   /* fraction, 0.06 = 6 %: no grade penalty below it      */
    double grade_max;     /* fraction: above it the step needs earthwork          */
    double depth_max;     /* metres of cut or fill at a stake: deeper is avoided, not forbidden; 0 = only the
                             volume counts. Used by rp_route only                  */
    double road_width;    /* metres                                               */
    double min_radius;    /* metres: the centre line is a natural cubic spline (C2: no jump in curvature) and no curve
                             of it is tighter than this; 0 = spline with no limit (default 25)            */
    double spline_tol;    /* metres the spline's control points may leave the searched path (default 2)   */

    /* --- multi-resolution sampling --- */
    double cell_coarse;   /* metres, level 0 grid                                 */
    double cell_fine;     /* metres, stop refining at this cell size              */
    double corridor;      /* corridor half width, in cells of the previous level  */
    double margin;        /* extra area around A-B at level 0 (fraction of |AB|)  */
    double jitter;        /* 0..1, how far a sample moves inside its cell         */
    double relief_widen;  /* metres of relief between neighbours that doubles the corridor */
    double stop_rel;      /* stop early when the cost changes less than this (0.01 = 1 %) */
    double reexpand;      /* a level whose path cost rises more than this (0.25 = 25 %) over the
                             previous level's means the coarse grid missed an obstacle: the level is
                             redone with a corridor twice as wide (up to max_reexpand times)      */
    int    max_reexpand;

    /* --- the ground around each point (docs/amostragem.md) ---
     * One height cannot tell a flat road from a hillside. Around every point more heights are read, at random
     * places from a normal distribution in x and in z, cut off at a limit; a plane through them gives the slope
     * and its direction, and what is left over is the roughness. */
    double patch_points;  /* heights around each point: 0 = only the point itself (3 at least otherwise)   */
    double patch_reach;   /* the limit: 0 = the road's edge (half its width), 1 = half way to the next point */
    double patch_spread;  /* standard deviation of the distribution, as a fraction of the limit            */
    double spot_tries;    /* cells much wider than the road: places tried in each, the flattest is kept     */

    /* --- the ground between the points --- a bump or a hollow between two points of the grid, or two stakes, is seen
     * by neither. Each path found is read along its way, at random places; what it would take to drive over it is
     * added to its cost and the search runs again, until the best path is one already read (or check_rounds) */
    double check_step;    /* metres between those readings; 0 = off            */
    double ground_step;   /* the same between the stakes of the finished road: the size of the ground's own cells (0.25 in
                             the game) leaves no bump unseen; 0 = only the stakes */
    double check_rounds;  /* paths read per level at most; 0 = off                        */

    /* --- the map's edge --- the whole width of the road stays edge_margin metres inside the area. A start, end or
     * via closer to the edge than that is still used: the road leaves it inwards, never nearer the edge than it is */
    int    has_area;      /* 1 = the map ends at the four sides below             */
    double area_x0, area_z0, area_x1, area_z1;
    double edge_margin;   /* metres from the side of the road to the map's edge   */

    /* --- vertical alignment --- */
    double station_spacing; /* metres between stakes                              */
    double grade_step;      /* metres, height resolution of the grade DP          */
    int    fix_start, fix_end;  /* 1 = the road starts / ends at this height, 0 = at the ground's */
    double h_start, h_end;
    double fix_tol;         /* metres the road may miss the height of the start, the end and a via (default 0.1) */

    uint64_t seed;        /* same seed -> same result; another seed -> an alternative */
} rp_params;

typedef enum {
    RP_SAMPLING = 0,      /* waiting for heights (rp_requests has work)           */
    RP_READY,             /* heights are in, rp_step will compute                 */
    RP_DONE,
    RP_FAILED
} rp_status;

typedef struct { int id; double x, z; } rp_request;

typedef struct {
    double station;       /* chainage along the road, metres                       */
    double x, z;
    double terrain;       /* ground height                                         */
    double grade;         /* designed road height                                  */
    double delta;         /* grade - terrain: > 0 fill, < 0 cut                    */
    double spare;         /* m3 cut minus m3 filled from the start up to here: < 0 = dirt is missing */
    double worst;         /* like delta, the deepest cut or fill up to half way to the stakes beside it */
    double side;          /* slope of the ground across the road, fraction: levelling it is in cut and fill */
} rp_stake;

typedef struct { double station, h; } rp_ground;   /* the ground read along the road */

typedef struct {
    double cell;          /* cell size of the level                                */
    int    nodes;         /* active nodes (samples) in the level                   */
    int    path_len;      /* path points                                           */
    double cost;          /* path cost                                             */
    double length;        /* path length, metres                                   */
} rp_level_info;

#define RP_MAX_LEVELS 12

typedef struct {
    /* final horizontal path (centre line), from A to B */
    int      path_count;
    rp_vec2* path;
    /* stakes with the vertical alignment */
    int       stake_count;
    rp_stake* stakes;
    int        ground_count;   /* readings between the stakes, in order */
    rp_ground* ground;
    /* totals */
    double length;        /* metres */
    double cut;           /* m3 (approx: delta * width * spacing) */
    double fill;          /* m3 */
    double side;          /* m3 of cut + fill (in both of the above) only to level the road across its width */
    double max_grade;     /* fraction, of the designed grade line */
    double radius;        /* metres: the tightest curve of the centre line (0 = straight) */
    double missing;       /* m3: the most dirt missing at any point when working from the start (rp_route) */
    double missing_back;  /* the same when the road is built from the end to the start (its own best grade) */
    double off_mark;      /* metres: the worst difference between the road and the height wanted at the start, a
                             via or the end, where the max grade does not let it get there (rp_route) */
    int    off_at;        /* the stake of off_mark */
    int    tries;         /* paths tried to bring `missing` down (1 = only the first) */
    double cost;
    int    samples;       /* heights asked in total */
    int    reexpansions;  /* times a level was redone with a wider corridor */
    int    levels;
    rp_level_info level[RP_MAX_LEVELS];
} rp_result;

typedef struct rp_planner rp_planner;

void        rp_params_default(rp_params* p);
/* one slider: 0 = shortest road, 1 = least earthwork */
void        rp_params_balance(rp_params* p, double balance);

rp_planner* rp_create(const rp_params* p, rp_vec2 a, rp_vec2 b);
void        rp_destroy(rp_planner* pl);

rp_status   rp_status_of(const rp_planner* pl);
/* 0..1, rough */
double      rp_progress(const rp_planner* pl);
/* text for a status line: "nivel 2 (8 m): 812/2400 amostras" */
const char* rp_status_text(const rp_planner* pl);

/* points that still need a height; returns how many were written (<= max). A request stays
 * open until supplied; asking again returns the next ones (round robin), so a lost answer is
 * asked again later. */
int         rp_requests(rp_planner* pl, rp_request* out, int max);
/* 1 = a height around a point: rp_supply ignores its soil, no need to look it up (route ids too) */
int         rp_only_height(int id);
/* soil: cost factor of the ground there (1 = normal dirt, 0 = free, 3 = rock...). */
void        rp_supply(rp_planner* pl, int id, double height, double soil);
/* does the heavy work when the status is RP_READY; returns the new status. */
rp_status   rp_step(rp_planner* pl);

/* valid after RP_DONE (and partly after each level: path of the last level) */
const rp_result* rp_get_result(const rp_planner* pl);

/* the samples taken so far, for drawing (x, z, h); returns the count */
int         rp_samples(const rp_planner* pl, const double** xyzh /* 4 doubles each: x,z,h,level */);

/* The vertical alignment alone (used by rp_step, exposed for tests and tools):
 * terrain[n] at even spacing -> grade[n] minimising sum |grade - terrain| with
 * |grade[i+1] - grade[i]| <= max_rise, first and last fixed to the terrain. Returns 0 on failure. */
int         rp_fit_grade(const double* terrain, int n, double max_rise, double step, double* grade);

/* ================================================================== user guides
 * Suggestions from the player about where the road should go.
 *   RP_GUIDE_VIA     the road must pass through (x, z). The route is planned in segments
 *                    A -> via1 -> via2 -> ... -> B, in the order given, at the ground's height or, with fixed = 1, at `height`.
 *                    radius, strength unused.
 *   RP_GUIDE_PREFER  "preferably through here": steps within `radius` get cheaper, by up to
 *                    `strength` (0..0.9) of their cost in the inner half, fading to 0 at the edge.
 *   RP_GUIDE_AVOID   "not through here": strength <= 0 forbids the circle; strength > 0 adds
 *                    strength * length (fading to 0 at the edge) to steps inside it.
 * Same guides + same params + same seed + same terrain -> the same road. */
typedef enum { RP_GUIDE_VIA = 0, RP_GUIDE_PREFER = 1, RP_GUIDE_AVOID = 2 } rp_guide_kind;
typedef struct { int kind; double x, z, radius, strength; int fixed; double height; } rp_guide;

/* a single segment with PREFER / AVOID guides (VIA guides are ignored here) */
rp_planner* rp_create_guided(const rp_params* p, rp_vec2 a, rp_vec2 b, const rp_guide* g, int ng);

/* ================================================================== route
 * A -> vias -> B: one planner per segment, run one after the other, results joined. Same
 * request / supply / step loop as a planner. Request ids carry the segment. The seed of
 * segment k is seed + k * 1000003. */
typedef struct rp_route rp_route;

rp_route*   rp_route_create(const rp_params* p, rp_vec2 a, rp_vec2 b, const rp_guide* g, int ng);
void        rp_route_destroy(rp_route* r);
rp_status   rp_route_status(const rp_route* r);
double      rp_route_progress(const rp_route* r);
const char* rp_route_text(const rp_route* r);
int         rp_route_requests(rp_route* r, rp_request* out, int max);
void        rp_route_supply(rp_route* r, int id, double height, double soil);
rp_status   rp_route_step(rp_route* r);
/* joined result: path, stakes (chainage from A), totals; levels of the first segment */
const rp_result* rp_route_result(const rp_route* r);
int         rp_route_segments(const rp_route* r);
const rp_planner* rp_route_segment(const rp_route* r, int i); /* for drawing its samples */

#ifdef __cplusplus
}
#endif
#endif
