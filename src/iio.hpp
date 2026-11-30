// ============================================================================
//  Nordr — iio.hpp: Linux IIO/sysfs-kilde (/sys/bus/iio/devices, in_mag_* /
//  in_accel_*). Rå værdier = raw * scale. Bruges både til scan (inventar med
//  name/scale/offset/sampling_frequency) og live.
// ============================================================================
#pragma once

#include <memory>
#include <string>
#include <vector>

#include "source.hpp"

namespace nordr {

struct IioDeviceInfo {
    std::string dir;       // f.eks. /sys/bus/iio/devices/iio:device0
    std::string name;      // indhold af "name"
    double scale = 1.0;
    double offset = 0.0;
    double samplingHz = 0.0;
    bool hasFreq = false;
};

// Scan root (tom = NORDR_IIO_ROOT eller /sys/bus/iio/devices) efter devices
// med <prefix>_x/y/z_raw (prefix = "in_mag" eller "in_accel").
std::vector<IioDeviceInfo> scanIio(const std::string& prefix, const std::string& root);

// Live-kilde: første device med <prefix>_{x,y,z}_raw (* scale).
std::unique_ptr<IVecSource> makeIioSource(const std::string& prefix, const std::string& root);

}  // namespace nordr
