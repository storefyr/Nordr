// ============================================================================
//  Nordr — sensord.hpp: adgang til Sailfish sensor framework (sensord) over
//  system-D-Bus. AL D-Bus-kode kører i en ISOLERET child-proces, der skriver
//  enten en diagnostik-rapport (scan) eller parse'de rå prøver (live) på et
//  pipe — et crash/hæng i D-Bus-koden kan aldrig crashe eller fryse værktøjet.
//  libdbus-1.so.3 dlopen'es ved køretid, så der er ingen link-afhængighed.
// ============================================================================
#pragma once

#include <memory>
#include <string>

#include "source.hpp"

namespace nordr {

// sensord-kilde. kind = "mag" (magnetometer, match "magnetometer") eller
// "accel" (accelerometer, match "accel"). Rå værdier i kilde-enheder.
std::unique_ptr<IVecSource> makeSensordSource(const std::string& kind);

// Fuld D-Bus-scan af sensor-tjenesterne på systembussen (køres i bevogtet
// child med timeout). Returnerer rapport-tekst; tom streng = timeout/fejl.
std::string sensordScanReport(int timeoutMs);

}  // namespace nordr
