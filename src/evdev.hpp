// ============================================================================
//  Nordr — evdev.hpp: direkte /dev/input/event* (sidste fallback under
//  sailjail). Scan lister alle event-noder med navn + ABS-kapacitet og
//  markérer magnetometer-agtige; live åbner første mag-agtige node med
//  ABS_X/Y/Z og dekoder strømmen (værdier divideret med akse-resolution).
// ============================================================================
#pragma once

#include <memory>
#include <string>
#include <vector>

#include "source.hpp"

namespace nordr {

struct EvdevInfo {
    std::string path;      // /dev/input/eventN
    std::string name;      // EVIOCGNAME
    bool hasAbsXyz = false;
    double resX = 1.0, resY = 1.0, resZ = 1.0;
    bool magLike = false;  // navn indeholder "mag"
};

// Scan /dev/input/event0..63 i en bevogtet child (timeout → tom liste).
std::vector<EvdevInfo> scanEvdev();

// Live-kilde: wantDevice tom = første mag-agtige node med ABS_X/Y/Z.
std::unique_ptr<IVecSource> makeEvdevSource(const std::string& wantDevice);

}  // namespace nordr
