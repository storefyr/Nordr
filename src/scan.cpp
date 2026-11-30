// ============================================================================
//  Nordr — scan.cpp: se scan.hpp.
// ============================================================================
#include "scan.hpp"

#include <cstdio>
#include <string>
#include <unistd.h>
#include <vector>

#include "common.hpp"
#include "diag.hpp"
#include "evdev.hpp"
#include "iio.hpp"
#include "live.hpp"
#include "sensord.hpp"

namespace nordr {
namespace {

FILE* g_scanLogFile = nullptr;

void scanLog(const std::string& msg) {
    std::fprintf(stderr, "[nordr-scan] %s\n", msg.c_str());
    std::fflush(stderr);
    if (g_scanLogFile) {
        std::fprintf(g_scanLogFile, "[nordr-scan] %s\n", msg.c_str());
        std::fflush(g_scanLogFile);
    }
}

}  // namespace

int runScan(const std::string& logPath) {
    if (!logPath.empty()) {
        g_scanLogFile = std::fopen(logPath.c_str(), "a");
        if (!g_scanLogFile) {
            log("WARN", "kunne ikke åbne scan-logfil " + logPath);
        } else {
            std::fprintf(g_scanLogFile, "# nordr-kompas-diag scan — %s\n", "kørsel");
            std::fflush(g_scanLogFile);
        }
    }
    scanLog("miljø: uid=" + std::to_string(::getuid()) + " euid=" + std::to_string(::geteuid()) +
            " systembus_socket=" + std::string(exists("/run/dbus/system_bus_socket") ? "ja" : "NEJ") +
            " /dev/input=" + std::string(exists("/dev/input") ? "ja" : "NEJ") +
            " /sys/bus/iio=" + std::string(exists("/sys/bus/iio/devices") ? "ja" : "NEJ"));
    if (const char* sj = ::getenv("SAILJAIL_PERMISSIONS"))
        scanLog(std::string("sailjail: SAILJAIL_PERMISSIONS=") + sj);

    scanLog("== D-Bus / sensord (systembus, isoleret child, timeout 10s) ==");
    const std::string report = sensordScanReport(10000);
    if (report.empty()) {
        scanLog("(ingen rapport — child timeout eller systembus utilgængelig)");
    } else {
        size_t pos = 0;
        while (pos < report.size()) {
            const size_t nl = report.find('\n', pos);
            const std::string line =
                report.substr(pos, nl == std::string::npos ? std::string::npos : nl - pos);
            pos = (nl == std::string::npos) ? report.size() : nl + 1;
            if (!line.empty()) scanLog("[dbus] " + line);
        }
    }

    scanLog("== IIO/sysfs (magnetometer) ==");
    const auto magDevs = scanIio("in_mag", "");
    if (magDevs.empty()) {
        scanLog("ingen iio:device* med in_mag_{x,y,z}_raw");
    }
    for (const IioDeviceInfo& d : magDevs) {
        scanLog("iio: " + d.dir + " name=\"" + d.name + "\" scale=" + std::to_string(d.scale) +
                " offset=" + std::to_string(d.offset) +
                (d.hasFreq ? " sampling=" + std::to_string(d.samplingHz) + "Hz" : ""));
        double rx = 0, ry = 0, rz = 0;
        if (readFileDouble(d.dir + "/in_mag_x_raw", rx) && readFileDouble(d.dir + "/in_mag_y_raw", ry) &&
            readFileDouble(d.dir + "/in_mag_z_raw", rz)) {
            char b[160];
            std::snprintf(b, sizeof b, "  én rå læsning: x=%.0f y=%.0f z=%.0f -> (%.4g, %.4g, %.4g) enheder",
                          rx, ry, rz, rx * d.scale, ry * d.scale, rz * d.scale);
            scanLog(b);
        }
    }

    scanLog("== IIO/sysfs (accelerometer, til tilt-kompensation) ==");
    const auto accDevs = scanIio("in_accel", "");
    if (accDevs.empty()) {
        scanLog("ingen iio:device* med in_accel_{x,y,z}_raw");
    }
    for (const IioDeviceInfo& d : accDevs) {
        scanLog("iio: " + d.dir + " name=\"" + d.name + "\" scale=" + std::to_string(d.scale) +
                (d.hasFreq ? " sampling=" + std::to_string(d.samplingHz) + "Hz" : ""));
    }

    scanLog("== evdev (/dev/input/event*) ==");
    const auto evs = scanEvdev();
    if (evs.empty()) {
        scanLog("ingen /dev/input/event* kunne læses (sailjail blokerer måske?)");
    }
    for (const EvdevInfo& e : evs) {
        scanLog("evdev: " + e.path + " \"" + e.name + "\" absXyz=" +
                (e.hasAbsXyz ? "ja" : "nej") + (e.magLike ? " MAG-LIKE" : "") +
                (e.hasAbsXyz
                     ? " res=(" + std::to_string(e.resX) + "," + std::to_string(e.resY) + "," +
                           std::to_string(e.resZ) + ")"
                     : ""));
    }

    // Konklusion: hvilke kilder ser ud til at virke, i prioriteret rækkefølge.
    scanLog("== konklusion ==");
    bool any = false;
    if (!report.empty() && report.find("service=INGEN") == std::string::npos &&
        report.find("service=com.") != std::string::npos) {
        scanLog("sensord (system-D-Bus): TILGÆNGELIG — se nodelisten ovenfor");
        any = true;
    } else {
        scanLog("sensord (system-D-Bus): IKKE fundet/utilgængelig");
    }
    if (!magDevs.empty()) {
        scanLog("iio magnetometer: TILGÆNGELIG (" + magDevs.front().dir + ")");
        any = true;
    } else {
        scanLog("iio magnetometer: ingen in_mag_*");
    }
    for (const EvdevInfo& e : evs) {
        if (e.magLike && e.hasAbsXyz) {
            scanLog("evdev magnetometer: TILGÆNGELIG (" + e.path + " \"" + e.name + "\")");
            any = true;
        }
    }
    if (!any) scanLog("ADVARSEL: ingen kompas-kilde fundet — kør som root/devel-su eller tjek sailjail-rettigheder");
    scanLog("næste skridt: `nordr-kompas-diag live --source auto --duration 15`");
    if (g_scanLogFile) {
        std::fclose(g_scanLogFile);
        g_scanLogFile = nullptr;
        log("INFO", "scan-rapport også gemt i " + logPath);
    }
    return any ? 0 : 1;
}

namespace {

// Udskriv kun de interessante linjer af en sensord-scan-rapport:
// service/ListNames/manager altid; node= kun for kompas/accel-noder, og kun
// deres tilhørende API/prop-linjer.
void printCompactDbus(const std::string& report) {
    bool interesting = false;
    size_t pos = 0;
    while (pos < report.size()) {
        const size_t nl = report.find('\n', pos);
        const std::string line =
            report.substr(pos, nl == std::string::npos ? std::string::npos : nl - pos);
        pos = (nl == std::string::npos) ? report.size() : nl + 1;
        if (line.empty()) continue;
        if (line.rfind("service=", 0) == 0 || line.rfind("ListNames", 0) == 0 ||
            line.rfind("manager=", 0) == 0) {
            scanLog("[dbus] " + line);
            continue;
        }
        if (line.rfind("node=", 0) == 0) {
            interesting = containsNoCase(line, "magnetometer") || containsNoCase(line, "compass") ||
                          containsNoCase(line, "magnetic") || containsNoCase(line, "orientation") ||
                          containsNoCase(line, "accel");
            if (interesting) scanLog("[dbus] " + line);
            continue;
        }
        if (interesting && line.rfind("  ", 0) == 0) scanLog("[dbus] " + line);
    }
}

}  // namespace

int runRapport() {
    scanLog("== Nordr rapport (kompakt) ==");
    const bool st = runSelfTest();
    scanLog(std::string("selftest=") + (st ? "OK" : "FEJL"));

    // Fuld scan gemmes i filen; kun det kompakte udskrives.
    const std::string full = sensordScanReport(10000);
    if (FILE* f = std::fopen("/tmp/nordr-scan.txt", "w")) {
        std::fputs(full.c_str(), f);
        std::fclose(f);
    }
    scanLog("miljø: uid=" + std::to_string(::getuid()) +
            " systembus_socket=" + std::string(exists("/run/dbus/system_bus_socket") ? "ja" : "NEJ"));
    if (full.empty())
        scanLog("[dbus] (ingen rapport — timeout/utilgængelig)");
    else
        printCompactDbus(full);

    const auto mags = scanIio("in_mag", "");
    if (mags.empty())
        scanLog("iio in_mag: ingen (sailjail?)");
    else
        for (const IioDeviceInfo& d : mags)
            scanLog("iio in_mag: " + d.dir + " name=\"" + d.name + "\" scale=" +
                    std::to_string(d.scale));
    for (const EvdevInfo& e : scanEvdev())
        if (e.magLike && e.hasAbsXyz) scanLog("evdev mag: " + e.path + " \"" + e.name + "\"");

    scanLog("== live 3s ==");
    LiveOpts lo;
    lo.source = "auto";
    lo.duration = 3.0;
    lo.printHz = 1.0;
    lo.logPath = "/tmp/nordr-live.txt";
    runLive(lo);

    scanLog("== calibrate 5s (bevæg telefonen!) ==");
    LiveOpts co;
    co.source = "auto";
    co.duration = 5.0;
    runCalibrate(co);

    scanLog("== næste skridt ==");
    scanLog("Peg toppen mod magnetisk nord, kør live, læs tilt; sæt NORDR_HEADING_OFFSET=(360-tilt) mod 360.");
    scanLog("Fulde logs på enheden: /tmp/nordr-scan.txt /tmp/nordr-live.txt");
    return st ? 0 : 1;
}

}  // namespace nordr
