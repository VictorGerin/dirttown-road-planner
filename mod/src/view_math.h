// view_math.h - where a point of the world falls on the screen. Plain math, no game and no Dear ImGui: tested by
// tests/test_view.cpp.
#pragma once
#include <cmath>

struct ViewCam { double eye[3]; float fwd[3]; float fov; float roll = 0; };   // metres; unit vector; vertical field of view, degrees; radians
// the game's angles, radians: yaw 0 looks to -z and grows to +x, pitch grows upwards
inline ViewCam ViewFrom(const double eye[3], double yaw, double pitch, float fov, float roll) {
    return { { eye[0], eye[1], eye[2] },
             { (float)(std::sin(yaw) * std::cos(pitch)), (float)std::sin(pitch), (float)(-std::cos(yaw) * std::cos(pitch)) }, fov, roll };
}
struct CamPt { double r, u, f; };                             // right, up, forward of the eye, metres

struct View {
    double e[3], rx, rz, ux, uy, uz, fx, fy, fz, cr, sr, t, aspect, w, h;
    static constexpr double NEAR_M = 0.3;

    bool Set(const ViewCam& c, double width, double height) {
        fx = c.fwd[0]; fy = c.fwd[1]; fz = c.fwd[2];
        e[0] = c.eye[0]; e[1] = c.eye[1]; e[2] = c.eye[2];
        double l = std::sqrt(fx * fx + fz * fz);
        if (l < 1e-6 || width < 1 || height < 1) return false;   // straight up or down: no "right"
        rx = -fz / l; rz = fx / l;                               // right = forward x up, up = right x forward
        ux = -rz * fy; uy = rz * fx - rx * fz; uz = rx * fy;     // uy is always positive: up is up
        cr = std::cos(c.roll); sr = std::sin(c.roll);            // the head leans: right' = right cos + up sin
        t = std::tan(c.fov * 0.5 * 3.14159265358979 / 180.0);
        aspect = width / height; w = width; h = height;
        return true;
    }
    CamPt To(double x, double y, double z) const {
        double dx = x - e[0], dy = y - e[1], dz = z - e[2];
        double r = dx * rx + dz * rz, u = dx * ux + dy * uy + dz * uz;
        return { r * cr + u * sr, u * cr - r * sr, dx * fx + dy * fy + dz * fz };
    }
    void Px(const CamPt& p, float* sx, float* sy) const {        // p.f must be >= NEAR_M
        *sx = (float)((p.r / p.f / t / aspect + 1) * 0.5 * w);
        *sy = (float)((1 - p.u / p.f / t) * 0.5 * h);
    }
    bool Point(double x, double y, double z, float* sx, float* sy) const {
        CamPt p = To(x, y, z);
        if (p.f < NEAR_M) return false;
        Px(p, sx, sy);
        return true;
    }
    // a line, cut where it passes behind the eye; false when all of it is behind
    bool Line(const double a[3], const double b[3], float out[4]) const {
        CamPt p = To(a[0], a[1], a[2]), q = To(b[0], b[1], b[2]);
        if (p.f < NEAR_M && q.f < NEAR_M) return false;
        if (p.f < NEAR_M || q.f < NEAR_M) {
            double k = (NEAR_M - p.f) / (q.f - p.f);
            CamPt c = { p.r + (q.r - p.r) * k, p.u + (q.u - p.u) * k, NEAR_M };
            (p.f < NEAR_M ? p : q) = c;
        }
        Px(p, out, out + 1);
        Px(q, out + 2, out + 3);
        return true;
    }
    // which way to turn to face (x, z): 0 ahead, positive to the right, radians
    double Turn(double x, double z, double fromx, double fromz) const {
        double dx = x - fromx, dz = z - fromz, l = std::sqrt(fx * fx + fz * fz);
        return std::atan2(dx * rx + dz * rz, (dx * fx + dz * fz) / l);
    }
};
