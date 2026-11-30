// ============================================================================
//  Nordr — diag.cpp: se diag.hpp. Heading, tilt-kompensation, kugle-fit, selftest.
// ============================================================================
#include "diag.hpp"

#include <cmath>
#include <cstdio>

#include "iio.hpp"
#include "sensord.hpp"
#include "source.hpp"

namespace nordr {
namespace {

constexpr double kRad2Deg = 180.0 / M_PI;
constexpr double kDeg2Rad = M_PI / 180.0;

bool approx(double a, double b, double tol) { return std::fabs(a - b) <= tol; }

void stLog(bool ok, const char* scenarie, const std::string& detail) {
    std::fprintf(stderr, "[nordr-selftest] scenarie=%s %s %s\n", scenarie, ok ? "OK" : "FAIL",
                 detail.c_str());
    std::fflush(stderr);
}

}  // namespace

double headingDeg(double x, double y, int convention, double offsetDeg) {
    double h;
    switch (convention) {
        case 1: h = std::atan2(-x, y) * kRad2Deg; break;
        case 2: h = std::atan2(y, x) * kRad2Deg; break;
        case 3: h = std::atan2(-y, x) * kRad2Deg; break;
        case 0:
        default: h = std::atan2(x, y) * kRad2Deg; break;
    }
    return norm360(h + offsetDeg);
}

bool tiltHeadingDeg(const Vec3& mag, const Vec3& g, double offsetDeg, double& outDeg) {
    const double gMag = std::sqrt(g.x * g.x + g.y * g.y + g.z * g.z);
    const double mMag = std::sqrt(mag.x * mag.x + mag.y * mag.y + mag.z * mag.z);
    if (gMag < 1.0e-9 || mMag < 1.0e-12) return false;
    // "op" i enhedens koordinater = modsat tyngdekraften.
    const Vec3 u{-g.x / gMag, -g.y / gMag, -g.z / gMag};
    // Vandrette projektioner af enhedens x- og y-akse (skærmplanets grundvektorer).
    Vec3 xh{1.0 - u.x * u.x, -u.x * u.y, -u.x * u.z};
    Vec3 yh{-u.y * u.x, 1.0 - u.y * u.y, -u.y * u.z};
    const double xhN = std::sqrt(xh.x * xh.x + xh.y * xh.y + xh.z * xh.z);
    const double yhN = std::sqrt(yh.x * yh.x + yh.y * yh.y + yh.z * yh.z);
    if (xhN < 1.0e-9 || yhN < 1.0e-9) return false;  // skærm-top langs lodret — tvetydig
    xh = {xh.x / xhN, xh.y / xhN, xh.z / xhN};
    yh = {yh.x / yhN, yh.y / yhN, yh.z / yhN};
    // Feltet projiceret på horisontalplanet.
    const double dot = mag.x * u.x + mag.y * u.y + mag.z * u.z;
    const Vec3 mh{mag.x - dot * u.x, mag.y - dot * u.y, mag.z - dot * u.z};
    const double mhN = std::sqrt(mh.x * mh.x + mh.y * mh.y + mh.z * mh.z);
    if (mhN < 1.0e-9 * mMag) return false;  // felt næsten lodret — tvetydig
    const double ex = mh.x * xh.x + mh.y * xh.y + mh.z * xh.z;
    const double ey = mh.x * yh.x + mh.y * yh.y + mh.z * yh.z;
    outDeg = norm360(std::atan2(ex, ey) * kRad2Deg + offsetDeg);
    return true;
}

// Kugle-fit via lineariserede mindste kvadrater:
//   |p - c|^2 = r^2  →  |p|^2 = 2 p·c + k   (k = r^2 - |c|^2)
//   →  4x4 normalligninger for (cx, cy, cz, k); derefter r^2 = k + |c|^2.
SphereFit fitSphere(const std::vector<Vec3>& pts) {
    SphereFit f;
    if (pts.size() < 8) return f;
    double A[4][4] = {{0}};
    double b[4] = {0};
    for (const Vec3& p : pts) {
        const double row[4] = {2.0 * p.x, 2.0 * p.y, 2.0 * p.z, 1.0};
        const double rhs = p.x * p.x + p.y * p.y + p.z * p.z;
        for (int i = 0; i < 4; ++i) {
            b[i] += row[i] * rhs;
            for (int j = 0; j < 4; ++j) A[i][j] += row[i] * row[j];
        }
    }
    // Gauss-elimination med delvis pivotering.
    for (int col = 0; col < 4; ++col) {
        int piv = col;
        for (int r = col + 1; r < 4; ++r)
            if (std::fabs(A[r][col]) > std::fabs(A[piv][col])) piv = r;
        if (std::fabs(A[piv][col]) < 1.0e-12) return f;
        if (piv != col) {
            for (int j = 0; j < 4; ++j) std::swap(A[piv][j], A[col][j]);
            std::swap(b[piv], b[col]);
        }
        for (int r = col + 1; r < 4; ++r) {
            const double fac = A[r][col] / A[col][col];
            for (int j = col; j < 4; ++j) A[r][j] -= fac * A[col][j];
            b[r] -= fac * b[col];
        }
    }
    double x[4] = {0};
    for (int r = 3; r >= 0; --r) {
        double s = b[r];
        for (int j = r + 1; j < 4; ++j) s -= A[r][j] * x[j];
        x[r] = s / A[r][r];
    }
    f.center = {x[0], x[1], x[2]};
    const double k = x[3];
    const double r2 = k + f.center.x * f.center.x + f.center.y * f.center.y +
                      f.center.z * f.center.z;
    if (r2 <= 0.0) return f;
    f.radius = std::sqrt(r2);
    double sumSq = 0.0;
    for (const Vec3& p : pts) {
        const double dx = p.x - f.center.x, dy = p.y - f.center.y, dz = p.z - f.center.z;
        const double d = std::sqrt(dx * dx + dy * dy + dz * dz) - f.radius;
        sumSq += d * d;
    }
    f.rms = std::sqrt(sumSq / static_cast<double>(pts.size()));
    f.ok = true;
    return f;
}

bool runSelfTest() {
    int okCount = 0, total = 0;
    const auto check = [&](bool ok, const char* scenarie, const std::string& detail) {
        ++total;
        if (ok) ++okCount;
        stLog(ok, scenarie, detail);
    };

    // 1) heading-konventioner: (x,y) = (0,50) -> 0, (50,0) -> 90, (-50,0) -> 270, (0,-50) -> 180
    {
        const bool ok = approx(headingDeg(0, 50, 0, 0), 0.0, 1e-9) &&
                        approx(headingDeg(50, 0, 0, 0), 90.0, 1e-9) &&
                        approx(headingDeg(-50, 0, 0, 0), 270.0, 1e-9) &&
                        approx(headingDeg(0, -50, 0, 0), 180.0, 1e-9) &&
                        approx(headingDeg(50, 0, 1, 0), 270.0, 1e-9) &&
                        approx(headingDeg(0, 50, 2, 0), 90.0, 1e-9) &&
                        approx(headingDeg(0, 50, 3, 0), 270.0, 1e-9) &&
                        approx(headingDeg(0, 50, 0, 90), 90.0, 1e-9) &&
                        approx(headingDeg(0, 50, 0, -90), 270.0, 1e-9);
        char d[160];
        std::snprintf(d, sizeof d, "h(0,50)=%.1f h(50,0)=%.1f h(50,0,off90)=%.1f",
                      headingDeg(0, 50, 0, 0), headingDeg(50, 0, 0, 0), headingDeg(0, 50, 0, 90));
        check(ok, "heading-konventioner", d);
    }

    // 2) tilt-kompensation, flad: B=(30,40,0), g=(0,0,-1) -> atan2(30,40)=36.87
    {
        double h = 0;
        const bool ok = tiltHeadingDeg({30, 40, 0}, {0, 0, -1}, 0, h) && approx(h, 36.8699, 0.01);
        char d[120];
        std::snprintf(d, sizeof d, "flad heading=%.2f forventet=36.87", h);
        check(ok, "tilt-flad", d);
    }

    // 3) tilt-kompensation, rullet 30° om x: samme verdensfelt giver samme heading.
    //    Enhed rullet +30° om x => v_dev = R_x(-30) v_world:
    //    g=(0,0,-1) -> (0,-0.5,-0.8660);  B=(30,40,0) -> (30, 34.641, -20).
    {
        double h = 0;
        const bool ok = tiltHeadingDeg({30, 40.0 * std::cos(30.0 * kDeg2Rad), -20.0},
                                       {0, -std::sin(30.0 * kDeg2Rad), -std::cos(30.0 * kDeg2Rad)},
                                       0, h) &&
                        approx(h, 36.8699, 0.01);
        char d[120];
        std::snprintf(d, sizeof d, "rullet30 heading=%.2f forventet=36.87", h);
        check(ok, "tilt-rullet30", d);
    }

    // 4) degenereret: felt lodret (parallelt med op) -> false; tyngdekraft 0 -> false.
    {
        double h = 0;
        const bool ok = !tiltHeadingDeg({0, 0, 50}, {0, 0, -1}, 0, h) &&
                        !tiltHeadingDeg({30, 40, 0}, {0, 0, 0}, 0, h);
        check(ok, "tilt-degenereret", "lodret felt og g=0 afvises");
    }

    // 5) kugle-fit gendanner kendt center/radius fra syntetiske prøver (+støj).
    {
        std::vector<Vec3> pts;
        const Vec3 c{10.0, -20.0, 5.0};
        const double R = 50.0;
        unsigned long long seed = 12345;
        const auto rnd = [&]() {
            seed = seed * 6364136223846793005ULL + 1442695040888963407ULL;
            return static_cast<double>((seed >> 33) & 0xFFFFFF) / 16777215.0 - 0.5;
        };
        for (int i = 0; i < 400; ++i) {
            double z = rnd() * 2.0, phi = rnd() * 2.0 * M_PI;
            const double r = std::sqrt(std::max(0.0, 1.0 - z * z));
            Vec3 p{c.x + (R + rnd() * 0.4) * r * std::cos(phi),
                   c.y + (R + rnd() * 0.4) * r * std::sin(phi),
                   c.z + (R + rnd() * 0.4) * z};
            pts.push_back(p);
        }
        const SphereFit f = fitSphere(pts);
        const bool ok = f.ok && approx(f.center.x, c.x, 0.2) && approx(f.center.y, c.y, 0.2) &&
                        approx(f.center.z, c.z, 0.2) && approx(f.radius, R, 0.2);
        char d[160];
        std::snprintf(d, sizeof d, "center=(%.2f,%.2f,%.2f) r=%.2f rms=%.3f forventet=(10,-20,5) r=50",
                      f.center.x, f.center.y, f.center.z, f.radius, f.rms);
        check(ok, "kugle-fit", d);
    }

    // 6) fil-kilde: skriv en lille replay-fil, læs prøver tilbage.
    {
        const std::string p = "/tmp/nordr-selftest-replay.txt";
        if (FILE* f = std::fopen(p.c_str(), "w")) {
            std::fputs("# kommentar\n0.00 1 2 3\n0.02 4 5 6\n7 8 9\n", f);
            std::fclose(f);
        }
        auto src = makeFileSource(p, false);
        bool ok = src && src->open();
        Sample s{};
        ok = ok && src->read(s, 500) && approx(s.t, 0.0, 1e-9) && approx(s.v.x, 1, 1e-9) &&
             approx(s.v.z, 3, 1e-9);
        ok = ok && src->read(s, 500) && approx(s.v.x, 4, 1e-9);
        ok = ok && src->read(s, 500) && approx(s.v.y, 8, 1e-9) && approx(s.t, 0.0, 1e-9);
        ok = ok && !src->read(s, 200);  // EOF uden loop
        if (src) src->close();
        check(ok, "fil-replay", "3 prøver læst, EOF detekteret");
    }

    // 7) graceful degradation: sensord må gerne svare (på telefonen findes der
    //    en systembus og en magnetometer-node) ELLER fejle pænt (qemu/CI uden
    //    bus) — må aldrig crashe; iio mod en ikke-eksisterende rod skal fejle pænt.
    {
        auto s = makeSensordSource("mag");
        bool sensordOk = false;
        std::string detail;
        if (s) {
            if (s->open()) {
                Sample tmp{};
                (void)s->read(tmp, 200);  // må gerne time ud — lukkes igen med det samme
                s->close();
                sensordOk = true;
                detail = "sensord tilgængelig — åbnet, læseforsøg, lukket uden crash";
            } else {
                s->close();
                sensordOk = true;
                detail = "sensord ikke tilgængelig — fejlede pænt uden crash";
            }
        }
        auto i = makeIioSource("in_mag", "/definitivt-ikke-eksisterende-rod");
        const bool iioOk = i && !i->open();
        if (i) i->close();
        check(sensordOk && iioOk, "graceful-degradation", detail);
    }

    const bool pass = okCount == total;
    std::fprintf(stderr, "[nordr-selftest] %s scenarier=%d/%d\n", pass ? "OK" : "FAIL", okCount,
                 total);
    std::fflush(stderr);
    return pass;
}

}  // namespace nordr
