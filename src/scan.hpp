// ============================================================================
//  Nordr — scan.hpp: "nordr-kompas-diag scan" — komplet inventar af alle
//  kompas-veje på enheden (miljø, D-Bus/sensord, IIO/sysfs, evdev) + en
//  konklusion om hvilke kilder der ser ud til at virke.
// ============================================================================
#pragma once

namespace nordr {

int runScan();

}  // namespace nordr
