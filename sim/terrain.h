/* terrain.h - a synthetic 1024 x 1024 m site for testing without the game:
 * fBm value noise hills, a river valley across the middle and a steep ridge. Header only. */
#ifndef SIM_TERRAIN_H
#define SIM_TERRAIN_H
#include <math.h>
#include <stdint.h>

typedef struct { uint32_t seed; int road; double bumps; } sim_terrain;   /* bumps: metres high, about 12 m apart, not on the road */
                                                             /* road: 1 = an old road, see sim_road_z */

static double st_hash(uint32_t seed, int x, int z) {
    uint32_t h = seed * 374761393u + (uint32_t)x * 668265263u + (uint32_t)z * 2147483647u;
    h = (h ^ (h >> 13)) * 1274126177u;
    h ^= h >> 16;
    return (h & 0xFFFFFF) / (double)0xFFFFFF;
}
static double st_smooth(double t) { return t * t * (3 - 2 * t); }
static double st_value(uint32_t seed, double x, double z) {
    int ix = (int)floor(x), iz = (int)floor(z);
    double fx = st_smooth(x - ix), fz = st_smooth(z - iz);
    double a = st_hash(seed, ix, iz), b = st_hash(seed, ix + 1, iz);
    double c = st_hash(seed, ix, iz + 1), d = st_hash(seed, ix + 1, iz + 1);
    return (a + (b - a) * fx) + ((c + (d - c) * fx) - (a + (b - a) * fx)) * fz;
}

/* height in metres at (x, z), metres, with no road */
static double sim_ground(const sim_terrain* t, double x, double z) {
    double h = 0, amp = 28, f = 1.0 / 220.0;
    for (int o = 0; o < 5; o++) {
        h += amp * (st_value(t->seed + o * 1013u, x * f, z * f) - 0.5);
        amp *= 0.5; f *= 2.0;
    }
    /* a river valley winding along x around z = 512 */
    double vz = 512 + 90 * sin(x / 160.0);
    double dv = (z - vz) / 45.0;
    h -= 14 * exp(-dv * dv);
    /* a steep ridge crossing diagonally */
    double dr = ((x - 300) - (z - 200) * 0.6) / 18.0;
    h += 16 * exp(-dr * dr) * (z > 150 && z < 800 ? 1.0 : 0.0);
    if (t->bumps > 0) { double b = st_value(t->seed + 77777u, x / 6, z / 6); h += t->bumps * b * b * b * 2; }
    return 100 + h;
}

/* an old road of 6 m from (80, 120) to (930, 900): flat across, its height the ground's smoothed along it, with
 * banks of 1:2 to the ground on both sides */
static double sim_road_z(double x) {
    double t = (x - 80) / 850;
    return 120 + 780 * t + 70 * sin(t * 6.2831853) + 25 * sin(t * 18.849556);
}
static double sim_road_off(double x, double z, double* at) {   /* distance to its middle line; at: x of the nearest point */
    double best = 1e9, bx = x;
    for (double step = 8, c = x, r = 120; step > 0.05; c = bx, r = 2 * step, step /= 8)
        for (double q = c - r; q <= c + r; q += step) {
            if (q < 80 || q > 930) continue;
            double d = hypot(q - x, sim_road_z(q) - z);
            if (d < best) { best = d; bx = q; }
        }
    *at = bx;
    return best;
}
static double sim_road_height(const sim_terrain* t, double at) {
    static double h[1024]; static unsigned known = 0;
    if (known != t->seed + 1) {
        for (int i = 0; i < 1024; i++) {
            double sum = 0, ws = 0;
            for (int k = -60; k <= 60; k += 4) { double q = i + k, w = exp(-k * k / 900.0); sum += w * sim_ground(t, q, sim_road_z(q)); ws += w; }
            h[i] = sum / ws;
        }
        known = t->seed + 1;
    }
    int i = (int)at; double f = at - i;
    return i < 0 ? h[0] : i > 1022 ? h[1023] : h[i] * (1 - f) + h[i + 1] * f;
}
static double sim_height(const sim_terrain* t, double x, double z) {
    double g = sim_ground(t, x, z), at;
    if (!t->road || fabs(z - sim_road_z(x)) > 120) return g;
    double d = sim_road_off(x, z, &at) - 3;
    if (d > 40) return g;
    double r = sim_road_height(t, at), bank = d > 0 ? 0.5 * d : 0;
    return g > r + bank ? r + bank : g < r - bank ? r - bank : g;
}

/* soil cost factor: 1 dirt, 2.5 mud in the valley floor, 3 rock on the ridge */
static double sim_soil(const sim_terrain* t, double x, double z) {
    (void)t;
    double vz = 512 + 90 * sin(x / 160.0);
    if (fabs(z - vz) < 18) return 2.5;
    double dr = ((x - 300) - (z - 200) * 0.6) / 18.0;
    if (fabs(dr) < 0.6 && z > 150 && z < 800) return 3.0;
    return 1.0;
}
#endif
