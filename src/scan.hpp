// ============================================================================
//  Nordr — scan.hpp: "nordr-kompas-diag scan" — komplet inventar af alle
//  kompas-veje på enheden (miljø, D-Bus/sensord, IIO/sysfs, evdev) + en
//  konklusion om hvilke kilder der ser ud til at virke.
// ============================================================================
#pragma once

#include <string>

namespace nordr {

// --log STI er valgfri: samme rapport gemmes også i filen (til kopiering
// ind i en issue fra telefonen).
int runScan(const std::string& logPath = "");

// Kompakt rapport til indsætning i chat: selftest + kompakt scan + live 3s
// + kalibrering 5s på stderr; fulde logs gemmes i /tmp/nordr-scan.txt og
// /tmp/nordr-live.txt på enheden.
int runRapport();

}  // namespace nordr
