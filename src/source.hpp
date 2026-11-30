// ============================================================================
//  Nordr — source.hpp: fælles kilde-interface (rå vektor-prøver) + fil-replay.
// ============================================================================
#pragma once

#include <memory>
#include <string>

#include "common.hpp"

namespace nordr {

// Generisk kilde af rå 3D-prøver (magnetometer eller accelerometer).
// Enheder er kilde-enheder (sensord: typisk µT; iio: raw*scale) — Nordr
// rapporterer altid rå værdier, præcis som diagnostikken skal.
class IVecSource {
public:
    virtual ~IVecSource() = default;
    virtual std::string name() const = 0;    // "sensord" | "iio" | "evdev" | "file"
    virtual std::string detail() const = 0;  // enhedssti / D-Bus-detaljer / filsti
    virtual bool open() = 0;                 // false = ikke tilgængelig (aldrig crash)
    virtual bool read(Sample& out, int timeoutMs) = 0;  // false = timeout/EOF
    virtual void close() = 0;
};

// Tekstfil "t x y z" (eller "x y z") — replay/test.
std::unique_ptr<IVecSource> makeFileSource(const std::string& path, bool loop = false);

}  // namespace nordr
