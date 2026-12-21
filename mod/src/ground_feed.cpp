// ground_feed.cpp - the ground, read by the DLL (main thread).
#include "state.h"
#include "game_view.h"

// Answers the open heights of the mini map and the route, about 2 ms of work a tick.
void ReadGround(uintptr_t site) {
    if (!ground::Ready()) return;
    std::unique_lock<std::mutex> lk(g_mx, std::try_to_lock);
    if (!lk.owns_lock()) return;                // the planner is computing: nothing is open then
    g_has_land = ground::Area(site, g_land, &g_land_cell);
    static LARGE_INTEGER freq{};
    if (!freq.QuadPart) QueryPerformanceFrequency(&freq);
    LARGE_INTEGER t0, t1;
    QueryPerformanceCounter(&t0);
    auto spent = [&] { QueryPerformanceCounter(&t1); return (t1.QuadPart - t0.QuadPart) * 1000.0 / freq.QuadPart > 2.0; };
    // a page of ground that is still on its way comes a few ticks after it was asked for; after 3 s take what there is
    static ULONGLONG waiting = 0;
    ULONGLONG now = GetTickCount64();
    bool take_stale = waiting && now - waiting > 3000, left = false, got = false;

    if (g_ov.active && g_ov.pending > 0) {
        const int N = Overview::N, NN = N * N;
        for (int k = 0; k < NN; k++) {
            if ((k & 255) == 0 && spent()) break;
            int q = g_ov.rr++ % NN;
            if (g_ov.have[q]) continue;
            double h;
            ground::Read r = ground::Height(site, g_ov.x_of(q % N), g_ov.z_of(q / N), &h);
            if (r == ground::FAIL) return;
            if (r == ground::STALE && !take_stale) { left = true; continue; }
            got = true;
            g_ov.pending--;
            if (r == ground::OUTSIDE) { g_ov.have[q] = 2; continue; }
            g_ov.h[q] = (float)h; g_ov.have[q] = 1;
            g_ov.lo = fminf(g_ov.lo, (float)h); g_ov.hi = fmaxf(g_ov.hi, (float)h);
        }
    }
    if (g_rt && rp_route_status(g_rt) != RP_READY && rp_route_status(g_rt) != RP_DONE && rp_route_status(g_rt) != RP_FAILED) {
        static rp_request buf[256];
        bool any = false;
        while (!spent()) {
            int m = rp_route_requests(g_rt, buf, 256), done = 0;
            for (int i = 0; i < m; i++) {
                double h;
                ground::Read r = ground::Height(site, buf[i].x, buf[i].z, &h);
                if (r == ground::FAIL) return;
                if (r == ground::STALE && !take_stale) { left = true; continue; }
                // off the map there is no ground: so dear that a road goes there only when a mark is there
                rp_route_supply(g_rt, buf[i].id, h, r == ground::OUTSIDE ? 50.0 : rp_only_height(buf[i].id) ? 1.0 : ground::Soil(site, buf[i].x, h, buf[i].z));
                done++;
            }
            if (done) any = got = true;
            if (!done) break;
        }
        if (any) {
            snprintf(g_status, sizeof g_status, "%s", rp_route_text(g_rt));
            g_progress = (float)rp_route_progress(g_rt);
            if (rp_route_status(g_rt) == RP_READY) g_cv.notify_all();
        }
    }
    if (!left || got) waiting = 0;
    else if (!waiting) waiting = now;
}
