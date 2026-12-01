// ============================================================================
//  Nordr — live.cpp: se live.hpp.
//
//  live streamer rå magnetometer-prøver + afledte diagnostik-mål:
//    x/y/z (rå, kilde-enheder), |B|, målt Hz, afvigelse fra løbende median
//    (forstyrrelse/metal), heading i alle fire nål-konventioner + offset,
//    tilt-kompenseret heading hvis en accel-kilde også flyder, og løbende
//    min/max pr. akse (viser clipping og hårdjern-offset direkte).
// ============================================================================
#include "live.hpp"

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include <signal.h>
#include <sys/stat.h>
#include <unistd.h>

#include "common.hpp"
#include "diag.hpp"
#include "evdev.hpp"
#include "iio.hpp"
#include "sensord.hpp"

namespace nordr {
namespace {

volatile sig_atomic_t g_stop = 0;
void onStop(int) { g_stop = 1; }

// Offset-rækkefølge: --offset flag > NORDR_HEADING_OFFSET > ~/.config/nordr/heading-offset.
double envOffset(std::string* srcOut = nullptr) {
    if (const char* e = ::getenv("NORDR_HEADING_OFFSET")) {
        if (srcOut) *srcOut = "env NORDR_HEADING_OFFSET";
        return std::atof(e);
    }
    if (const char* h = ::getenv("HOME")) {
        double v = 0.0;
        if (readFileDouble(std::string(h) + "/.config/nordr/heading-offset", v)) {
            if (srcOut) *srcOut = "fil ~/.config/nordr/heading-offset";
            return v;
        }
    }
    if (srcOut) *srcOut = "ingen (0)";
    return 0.0;
}

}  // namespace

int runOffset(const std::string& arg) {
    const char* home = ::getenv("HOME");
    if (home == nullptr) {
        log("FATAL", "HOME er ikke sat");
        return 1;
    }
    const std::string cfg = std::string(home) + "/.config";
    const std::string dir = cfg + "/nordr";
    const std::string file = dir + "/heading-offset";
    if (arg.empty()) {
        std::string src;
        const double v = envOffset(&src);
        log("INFO", "effektiv heading-offset=" + std::to_string(v) + " grader (kilde: " + src + ")");
        return 0;
    }
    const double v = norm360(std::atof(arg.c_str()));
    ::mkdir(cfg.c_str(), 0755);
    if (::mkdir(dir.c_str(), 0755) != 0 && errno != EEXIST) {
        log("FATAL", std::string("kunne ikke oprette ") + dir + ": " + std::strerror(errno));
        return 1;
    }
    if (FILE* f = std::fopen(file.c_str(), "w")) {
        std::fprintf(f, "%.3f\n", v);
        std::fclose(f);
        log("INFO", "heading-offset sat til " + std::to_string(v) + " grader, gemt i " + file);
        return 0;
    }
    log("FATAL", "kunne ikke skrive " + file);
    return 1;
}

std::unique_ptr<IVecSource> makeMagSource(const LiveOpts& o) {
    const std::string& s = o.source;
    if (s == "sensord") {
        auto src = makeSensordSource("mag");
        if (src && src->open()) return src;
        if (src) src->close();
        return nullptr;
    }
    if (s == "iio") {
        auto src = makeIioSource("in_mag", "");
        if (src && src->open()) return src;
        if (src) src->close();
        return nullptr;
    }
    if (s == "evdev") {
        auto src = makeEvdevSource(o.evdevDevice);
        if (src && src->open()) return src;
        if (src) src->close();
        return nullptr;
    }
    if (s.rfind("file:", 0) == 0) {
        auto src = makeFileSource(s.substr(5), o.loop);
        if (src && src->open()) return src;
        if (src) src->close();
        return nullptr;
    }
    if (s == "auto") {
        // Prioritet: sensord (system-D-Bus) → iio → evdev.
        if (auto src = makeMagSource(LiveOpts{"sensord", o.accelSource, o.evdevDevice, o.loop,
                                               o.duration, o.printHz, o.offsetDeg, o.logPath}))
            return src;
        if (auto src = makeMagSource(LiveOpts{"iio", o.accelSource, o.evdevDevice, o.loop,
                                               o.duration, o.printHz, o.offsetDeg, o.logPath}))
            return src;
        return makeMagSource(LiveOpts{"evdev", o.accelSource, o.evdevDevice, o.loop,
                                       o.duration, o.printHz, o.offsetDeg, o.logPath});
    }
    log("FATAL", "ukendt --source: " + s + " (auto|sensord|iio|evdev|file:STI)");
    return nullptr;
}

std::unique_ptr<IVecSource> makeAccelSource(const LiveOpts& o) {
    const std::string& s = o.accelSource;
    if (s == "none") return nullptr;
    if (s == "sensord") {
        auto src = makeSensordSource("accel");
        if (src && src->open()) return src;
        if (src) src->close();
        return nullptr;
    }
    if (s == "iio") {
        auto src = makeIioSource("in_accel", "");
        if (src && src->open()) return src;
        if (src) src->close();
        return nullptr;
    }
    if (s.rfind("file:", 0) == 0) {
        auto src = makeFileSource(s.substr(5), o.loop);
        if (src && src->open()) return src;
        if (src) src->close();
        return nullptr;
    }
    if (s == "auto") {
        if (auto src = makeAccelSource(LiveOpts{o.source, "sensord", o.evdevDevice, o.loop,
                                                 o.duration, o.printHz, o.offsetDeg, o.logPath}))
            return src;
        return makeAccelSource(LiveOpts{o.source, "iio", o.evdevDevice, o.loop,
                                         o.duration, o.printHz, o.offsetDeg, o.logPath});
    }
    log("FATAL", "ukendt --accel-source: " + s + " (auto|sensord|iio|file:STI|none)");
    return nullptr;
}

int runLive(const LiveOpts& o) {
    ::signal(SIGTERM, onStop);
    ::signal(SIGINT, onStop);

    auto src = makeMagSource(o);
    if (!src) {
        log("FATAL", "ingen mag-kilde tilgængelig (prøvede auto: sensord -> iio -> evdev)");
        return 2;
    }
    auto asrc = makeAccelSource(o);
    std::string offSrc;
    double offset = 0.0;
    if (o.offsetDeg != 0.0) {
        offset = o.offsetDeg;
        offSrc = "--offset";
    } else {
        offset = envOffset(&offSrc);
    }
    log("INFO", "kilde=" + src->name() + " detalje=" + src->detail() +
                    (asrc ? " accel=" + asrc->name() + "/" + asrc->detail() : " accel=ingen") +
                    " offset=" + std::to_string(offset) + " grader (" + offSrc + ")");

    FILE* logFile = nullptr;
    if (!o.logPath.empty()) {
        logFile = std::fopen(o.logPath.c_str(), "a");
        if (logFile) {
            std::fprintf(logFile, "# nordr live kilde=%s detalje=%s offset=%.3f\n",
                         src->name().c_str(), src->detail().c_str(), offset);
            std::fflush(logFile);
        } else {
            log("WARN", "kunne ikke åbne logfil " + o.logPath);
        }
    }

    const double start = nowSec();
    unsigned long long n = 0;
    double lastPrint = 0.0;
    double lastSampleT = 0.0;
    double hz = 0.0;
    double lastTilt = 0.0;
    int lastTiltValid = 0;
    AxisStats sx, sy, sz, sB;
    Vec3 g{};  // seneste tyngdekraft (rå accel)
    bool haveG = false;

    const auto emit = [&](const char* tag, const std::string& line) {
        if (tag[0])
            std::fprintf(stderr, "%s %s\n", tag, line.c_str());
        else
            std::fprintf(stderr, "%s\n", line.c_str());
        std::fflush(stderr);
        if (logFile) {
            if (tag[0])
                std::fprintf(logFile, "%s %s\n", tag, line.c_str());
            else
                std::fprintf(logFile, "%s\n", line.c_str());
            std::fflush(logFile);
        }
    };

    while (!g_stop) {
        if (o.duration > 0.0 && nowSec() - start >= o.duration) break;
        Sample s{};
        if (!src->read(s, 100)) {
            if (src->name() == "file" && !o.loop) break;
            ::usleep(2000);
            continue;
        }
        if (asrc) {
            Sample a{};
            if (asrc->read(a, 5)) {
                g = a.v;
                haveG = true;
            }
        }
        ++n;
        if (lastSampleT > 0.0) {
            const double dt = s.t - lastSampleT;
            if (dt > 0.0) hz = 0.9 * hz + 0.1 * (1.0 / dt);
        }
        lastSampleT = s.t;
        const double B = std::sqrt(s.v.x * s.v.x + s.v.y * s.v.y + s.v.z * s.v.z);
        sx.add(s.v.x);
        sy.add(s.v.y);
        sz.add(s.v.z);
        sB.add(B);
        const double dev = std::fabs(B - sB.mean());
        double tilt = 0.0;
        int tiltValid = 0;
        if (haveG) tiltValid = tiltHeadingDeg(s.v, g, offset, tilt) ? 1 : 0;
        lastTilt = tilt;
        lastTiltValid = tiltValid;
        const double now = nowSec();
        if (o.printHz > 0.0 && now - lastPrint >= 1.0 / o.printHz) {
            lastPrint = now;
            char b[512];
            std::snprintf(b, sizeof b,
                          "[live] n=%llu t=%.3f x=%.4g y=%.4g z=%.4g B=%.4g hz=%.1f dev=%.4g "
                          "h0=%.1f h1=%.1f h2=%.1f h3=%.1f tilt=%.1f tv=%d "
                          "min=(%.4g,%.4g,%.4g) max=(%.4g,%.4g,%.4g)",
                          n, s.t, s.v.x, s.v.y, s.v.z, B, hz, dev,
                          headingDeg(s.v.x, s.v.y, 0, offset), headingDeg(s.v.x, s.v.y, 1, offset),
                          headingDeg(s.v.x, s.v.y, 2, offset), headingDeg(s.v.x, s.v.y, 3, offset),
                          tilt, tiltValid, sx.min, sy.min, sz.min, sx.max, sy.max, sz.max);
            emit("", b);
        }
    }
    src->close();
    if (asrc) asrc->close();
    const double secs = nowSec() - start;
    char m[512];
    std::snprintf(m, sizeof m,
                  "[live-slut] kilde=%s detalje=%s prøver=%llu sekunder=%.1f hz=%.1f "
                  "B_middel=%.4g B_std=%.4g B_min=%.4g B_max=%.4g "
                  "akseMin=(%.4g,%.4g,%.4g) akseMax=(%.4g,%.4g,%.4g) offset=%.1f",
                  src->name().c_str(), src->detail().c_str(), n, secs,
                  secs > 0 ? n / secs : 0.0, sB.mean(), sB.stddev(), sB.min, sB.max, sx.min, sy.min,
                  sz.min, sx.max, sy.max, sz.max, offset);
    emit("", m);
    if (lastTiltValid) {
        char s[256];
        std::snprintf(s, sizeof s,
                      "[live-slut] nål-forslag: peg toppen mod magnetisk nord og kør "
                      "`nordr-kompas-diag offset %.1f` (nu tilt=%.1f)",
                      norm360(360.0 - lastTilt), lastTilt);
        emit("", s);
    }
    if (logFile) std::fclose(logFile);
    return 0;
}

int runCalibrate(const LiveOpts& o) {
    ::signal(SIGTERM, onStop);
    ::signal(SIGINT, onStop);

    auto src = makeMagSource(o);
    if (!src) {
        log("FATAL", "ingen mag-kilde tilgængelig til kalibrering");
        return 2;
    }
    log("INFO", "kalibrerer fra kilde=" + src->name() + " detalje=" + src->detail() +
                    " — bevæg telefonen langsomt i et 8-tal/alle retninger i " +
                    std::to_string(o.duration > 0 ? o.duration : 20.0) + " s");

    const double duration = o.duration > 0.0 ? o.duration : 20.0;
    const double start = nowSec();
    std::vector<Vec3> pts;
    pts.reserve(200000);
    AxisStats sx, sy, sz, sB;
    unsigned long long n = 0;
    while (!g_stop && nowSec() - start < duration) {
        Sample s{};
        if (!src->read(s, 100)) {
            if (src->name() == "file" && !o.loop) break;
            ::usleep(2000);
            continue;
        }
        pts.push_back(s.v);
        ++n;
        sx.add(s.v.x);
        sy.add(s.v.y);
        sz.add(s.v.z);
        sB.add(std::sqrt(s.v.x * s.v.x + s.v.y * s.v.y + s.v.z * s.v.z));
    }
    src->close();

    char b[512];
    std::snprintf(b, sizeof b,
                  "[cal] kilde=%s prøver=%llu sekunder=%.1f B_middel=%.4g B_std=%.4g "
                  "akseMin=(%.4g,%.4g,%.4g) akseMax=(%.4g,%.4g,%.4g)",
                  src->name().c_str(), n, nowSec() - start, sB.mean(), sB.stddev(), sx.min, sy.min,
                  sz.min, sx.max, sy.max, sz.max);
    log("INFO", b);

    const SphereFit f = fitSphere(pts);
    if (!f.ok) {
        log("FATAL", "kugle-fit fejlede (for få/få varierende prøver — bevæg mere rundt)");
        return 1;
    }
    std::snprintf(b, sizeof b,
                  "[cal] kugle-fit OK: center=(%.4g, %.4g, %.4g) radius=%.4g rms=%.4g "
                  "(center = hårdjern-offset, radius = feltstyrke)",
                  f.center.x, f.center.y, f.center.z, f.radius, f.rms);
    log("INFO", b);
    log("INFO",
        "[cal] kalibreret felt = rå - center; hvis |B| stadig varierer meget, er der også "
        "blødjern (ellipse) — så sammenlign med sensord's egen kalibrerede property i `scan`");
    log("INFO",
        "[cal] nål-kalibrering: peg skærm-toppen mod magnetisk nord, kør "
        "`nordr-kompas-diag live --duration 5`, læs tilt, og gem med "
        "`nordr-kompas-diag offset <(360 - tilt) mod 360>` "
        "(alternativt env NORDR_HEADING_OFFSET; gemmes ellers i "
        "~/.config/nordr/heading-offset)");
    return 0;
}

}  // namespace nordr
