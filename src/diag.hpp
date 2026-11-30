// ============================================================================
//  Nordr — diag.hpp: kompas-matematik + statistik + selftest.
//
//  heading-konventioner (rå, flad enhed, vinkel fra "top" med uret, [0,360)):
//    0 = atan2(x, y)   1 = atan2(-x, y)   2 = atan2(y, x)   3 = atan2(-y, x)
//  offsetDeg lægges til og normaliseres — på Jolla Phone 2026 er sensord-akserne
//  drejet ift. skærmen, så offset kalibreres pr. enhed (NORDR_HEADING_OFFSET).
// ============================================================================
#pragma once

#include <vector>

#include "common.hpp"

namespace nordr {

double headingDeg(double x, double y, int convention, double offsetDeg);

// Tilt-kompenseret heading: projicér målt felt på planen vinkelret på "op"
// (op = -tyngdekraft), og mål vinklen i enhedens eget skærmplan via de vandrette
// projektioner af enhedens x- og y-akse. Returnerer false ved degenereret
// projektion (felt næsten lodret, eller skærm-top næsten langs lodret).
bool tiltHeadingDeg(const Vec3& mag, const Vec3& g, double offsetDeg, double& outDeg);

// Løbende statistik pr. akse.
struct AxisStats {
    double min = 1.0e18, max = -1.0e18;
    double sum = 0.0, sumSq = 0.0;
    unsigned long long n = 0;
    void add(double v) {
        if (v < min) min = v;
        if (v > max) max = v;
        sum += v;
        sumSq += v * v;
        ++n;
    }
    double mean() const { return n ? sum / static_cast<double>(n) : 0.0; }
    double stddev() const {
        if (n < 2) return 0.0;
        const double m = mean();
        const double var = sumSq / static_cast<double>(n) - m * m;
        return var > 0.0 ? std::sqrt(var) : 0.0;
    }
};

// Kugle-fit (mindste kvadrater) over magnetometer-prøver: center = hårdjern-
// offset, radius = gennemsnitlig feltstyrke. rms = residual.
struct SphereFit {
    Vec3 center;
    double radius = 0.0;
    double rms = 0.0;
    bool ok = false;
};
SphereFit fitSphere(const std::vector<Vec3>& pts);

// Selftest: syntetiske scenarier uden hardware (heading-konventioner,
// tilt-kompensation, kugle-fit, fil-replay, graceful degradation uden
// systembus). Logger "[nordr-selftest] ..." på stderr. Returnerer true ved PASS.
bool runSelfTest();

}  // namespace nordr
