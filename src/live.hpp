// ============================================================================
//  Nordr — live.hpp: "live" (stream rå kompas-data + afledte mål) og
//  "calibrate" (kugle-fit / hårdjern-kalibrering).
// ============================================================================
#pragma once

#include <memory>
#include <string>

#include "source.hpp"

namespace nordr {

struct LiveOpts {
    std::string source = "auto";       // auto|sensord|iio|evdev|file:STI
    std::string accelSource = "auto";  // auto|sensord|iio|none
    std::string evdevDevice;           // valgfri /dev/input/eventN
    bool loop = false;                 // file: loop
    double duration = 0.0;             // 0 = uendeligt
    double printHz = 10.0;
    double offsetDeg = 0.0;            // NORDR_HEADING_OFFSET har forrang hvis sat
    std::string logPath;               // tom = ingen fil-log
};

// Bygger en mag-kilde ud fra --source. Returnerer nullptr hvis ingen virker.
std::unique_ptr<IVecSource> makeMagSource(const LiveOpts& o);
// Bygger en accel-kilde til tilt-kompensation (nullptr hvis none/ingen).
std::unique_ptr<IVecSource> makeAccelSource(const LiveOpts& o);

int runLive(const LiveOpts& o);
int runCalibrate(const LiveOpts& o);

// "offset [DEG]": uden argument viser effektiv heading-offset og kilde;
// med DEG gemmes offset i ~/.config/nordr/heading-offset (norm360).
int runOffset(const std::string& arg);

}  // namespace nordr
