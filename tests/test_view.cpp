// test_view.cpp - the stakes' projection: does a point of the world land where the eye sees it?
#include "../mod/src/view_math.h"
#include <cstdio>

static int bad = 0;
static void ok(bool c, const char* what) { printf("%s %s\n", c ? "ok  " : "ERRO", what); if (!c) bad++; }
static bool close_to(double a, double b, double e = 0.01) { return std::fabs(a - b) < e; }

int main() {
    const double W = 1920, H = 1080, PI = 3.14159265358979;
    View v; float x, y;
    ViewCam c = { { 100, 52, 30 }, { 1, 0, 0 }, 55 };            // looks along +x
    ok(v.Set(c, W, H), "camera aceita");
    ok(v.Point(120, 52, 30, &x, &y) && close_to(x, 960) && close_to(y, 540), "ponto a frente cai no centro");
    ok(v.Point(120, 55, 30, &x, &y) && y < 540, "mais alto que o olho: acima do centro");
    ok(v.Point(120, 50, 30, &x, &y) && y > 540, "chao: abaixo do centro");
    ok(v.Point(120, 52, 35, &x, &y) && x > 960, "+z fica a direita quando se olha para +x");
    ok(!v.Point(80, 52, 30, &x, &y), "atras do olho: nao aparece");
    ok(v.Point(110, 52 + 10 * std::tan(55 * 0.5 * PI / 180), 30, &x, &y) && close_to(y, 0), "borda de cima = metade do campo de visao");
    double a[3] = { 120, 50, 30 }, b[3] = { 80, 50, 30 }, d[3] = { 90, 50, 30 }; float l[4];
    ok(v.Line(a, b, l) && std::isfinite(l[2]) && l[3] > 540, "linha que passa sob o jogador e cortada no olho");
    ok(!v.Line(b, d, l), "linha toda atras: nao aparece");
    ok(close_to(v.Turn(120, 30, 100, 30), 0) && close_to(v.Turn(100, 50, 100, 30), PI / 2) &&
       close_to(v.Turn(100, 10, 100, 30), -PI / 2), "seta: frente, direita, esquerda");

    // every heading and pitch: a point on the axis is at the centre, and a post stands upright above its foot
    bool all = true;
    for (int yaw = 0; yaw < 360; yaw += 15)
        for (int p = -80; p <= 80; p += 20) {
            double yr = yaw * PI / 180, pr = p * PI / 180;
            ViewCam k = { { 5, 60, -7 }, { (float)(std::cos(yr) * std::cos(pr)), (float)std::sin(pr), (float)(std::sin(yr) * std::cos(pr)) }, 70 };
            View q; float x0, y0, x1, y1;
            if (!q.Set(k, W, H)) { all = false; continue; }
            double px = 5 + 20 * k.fwd[0], py = 60 + 20 * k.fwd[1], pz = -7 + 20 * k.fwd[2];
            if (!q.Point(px, py, pz, &x0, &y0) || !close_to(x0, 960, 0.1) || !close_to(y0, 540, 0.1)) all = false;
            if (!q.Point(px, py + 1, pz, &x1, &y1) || y1 >= y0 || !close_to(x1, x0, 0.1)) all = false;
        }
    ok(all, "216 direcoes: poste em pe, sem inclinar");

    // the game's own matrix (right = cos yaw, 0, sin yaw; forward = sin yaw cos pitch, sin pitch, -cos yaw cos pitch)
    all = true;
    double eye[3] = { 5, 60, -7 };
    for (int yaw = 0; yaw < 360; yaw += 15)
        for (int p = -80; p <= 80; p += 20)
            for (int ro = -20; ro <= 20; ro += 20) {
                double yr = yaw * PI / 180, pr = p * PI / 180, rr = ro * PI / 180;
                double R[3] = { std::cos(yr), 0, std::sin(yr) }, F[3] = { std::sin(yr) * std::cos(pr), std::sin(pr), -std::cos(yr) * std::cos(pr) };
                double U[3] = { R[1] * F[2] - R[2] * F[1], R[2] * F[0] - R[0] * F[2], R[0] * F[1] - R[1] * F[0] };
                View q; q.Set(ViewFrom(eye, yr, pr, 55, (float)rr), W, H);
                double P[3];
                for (int i = 0; i < 3; i++) P[i] = eye[i] + 20 * F[i] + 3 * (R[i] * std::cos(rr) + U[i] * std::sin(rr)) + 2 * (U[i] * std::cos(rr) - R[i] * std::sin(rr));
                CamPt g = q.To(P[0], P[1], P[2]);
                if (!close_to(g.r, 3, 1e-4) || !close_to(g.u, 2, 1e-4) || !close_to(g.f, 20, 1e-4)) all = false;
            }
    ok(all, "angulos do jogo: mesma matriz que o jogo monta");
    ViewCam up = { { 0, 0, 0 }, { 0, 1, 0 }, 55 };
    ok(!v.Set(up, W, H), "olhando reto para cima: nao desenha");
    printf(bad ? "FALHAS: %d\n" : "projecao: tudo certo (%d falhas)\n", bad);
    return bad != 0;
}
