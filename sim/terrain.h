/* terrain.h - a synthetic 1024 x 1024 m site for testing without the game:
 * fBm value noise hills, a river valley across the middle and a steep ridge. Header only. */
#ifndef SIM_TERRAIN_H
#define SIM_TERRAIN_H
#include <math.h>
#include <stdint.h>

typedef struct { uint32_t seed; } sim_terrain;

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

/* height in metres at (x, z), metres */
static double sim_height(const sim_terrain* t, double x, double z) {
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
    return 100 + h;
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
