// ============================================================================
//  Nordr — kompasdiagnostik til Jolla Phone 2026 (Sailfish OS 5.x, aarch64)
//
//  main.cpp — CLI:
//    nordr-kompas-diag scan
//    nordr-kompas-diag live [--source auto|sensord|iio|evdev|file:STI]
//                           [--accel-source auto|sensord|iio|none]
//                           [--device /dev/input/eventN] [--loop]
//                           [--duration SEK] [--hz HZ] [--offset DEG] [--log STI]
//    nordr-kompas-diag calibrate [--source ...] [--duration SEK] [--log STI]
//    nordr-kompas-diag offset [DEG]     (vis eller gem nål-offset persistent)
//    nordr-kompas-diag selftest
//
//  Dette er IKKE en kompas-app — det er et diagnostikværktøj, der viser præcis
//  hvad kompasset (magnetometeret) leverer på enheden: hvilke kilder der
//  findes (sensord/D-Bus, IIO, evdev), rå x/y/z, feltstyrke, rate, forstyrrelser,
//  heading i alle konventioner, tilt-kompenseret heading og kalibrering.
// ============================================================================
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include "common.hpp"
#include "diag.hpp"
#include "live.hpp"
#include "scan.hpp"

namespace {

void usage() {
    std::fprintf(stderr,
                 "Nordr — kompasdiagnostik til Jolla Phone 2026\n"
                 "Brug:\n"
                 "  nordr-kompas-diag scan [--log STI]\n"
                 "  nordr-kompas-diag rapport        # kompakt rapport (fulde logs i /tmp)\n"
                 "  nordr-kompas-diag live [--source auto|sensord|iio|evdev|file:STI]\n"
                 "                         [--accel-source auto|sensord|iio|none]\n"
                 "                         [--device /dev/input/eventN] [--loop]\n"
                 "                         [--duration SEK (0 = uendeligt)] [--hz HZ]\n"
                 "                         [--offset DEG] [--log STI]\n"
                 "  nordr-kompas-diag calibrate [--source auto|sensord|iio|evdev|file:STI]\n"
                 "                              [--duration SEK (default 20)]\n"
                 "  nordr-kompas-diag offset [DEG]    # vis eller gem nål-offset\n"
                 "                                    # (i ~/.config/nordr/heading-offset)\n"
                 "  nordr-kompas-diag selftest\n"
                 "Miljø: NORDR_HEADING_OFFSET (grader, nål-kalibrering pr. enhed;\n"
                 "         fallback: ~/.config/nordr/heading-offset),\n"
                 "       NORDR_IIO_ROOT (sti til iio-devices, default /sys/bus/iio/devices)\n");
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        usage();
        return 2;
    }
    const std::string cmd = argv[1];

    if (cmd == "selftest") return nordr::runSelfTest() ? 0 : 1;
    if (cmd == "rapport") return nordr::runRapport();
    if (cmd == "offset") {
        std::string a;
        for (int i = 2; i < argc; ++i) {
            const std::string x = argv[i];
            if (x == "--help" || x == "-h") { usage(); return 0; }
            if (!x.empty() && x[0] != '-') a = x;
        }
        return nordr::runOffset(a);
    }
    if (cmd == "scan") {
        std::string logPath;
        for (int i = 2; i < argc; ++i) {
            const std::string a = argv[i];
            if (a == "--log" && i + 1 < argc) logPath = argv[++i];
            else if (a == "--help" || a == "-h") { usage(); return 0; }
            else {
                std::fprintf(stderr, "Ukendt argument for scan: %s (kun --log STI)\n", a.c_str());
                usage();
                return 2;
            }
        }
        return nordr::runScan(logPath);
    }

    if (cmd == "live" || cmd == "calibrate") {
        nordr::LiveOpts o;
        for (int i = 2; i < argc; ++i) {
            const std::string a = argv[i];
            const auto need = [&](const char* name) -> const char* {
                if (i + 1 >= argc) {
                    std::fprintf(stderr, "Mangler værdi for %s\n", name);
                    std::exit(2);
                }
                return argv[++i];
            };
            if (a == "--source") o.source = need("--source");
            else if (a == "--accel-source") o.accelSource = need("--accel-source");
            else if (a == "--device") o.evdevDevice = need("--device");
            else if (a == "--duration") o.duration = std::atof(need("--duration"));
            else if (a == "--hz") o.printHz = std::atof(need("--hz"));
            else if (a == "--offset") o.offsetDeg = std::atof(need("--offset"));
            else if (a == "--log") o.logPath = need("--log");
            else if (a == "--loop") o.loop = true;
            else if (a == "--help" || a == "-h") { usage(); return 0; }
            else {
                std::fprintf(stderr, "Ukendt argument: %s\n", a.c_str());
                usage();
                return 2;
            }
        }
        if (cmd == "live") return nordr::runLive(o);
        return nordr::runCalibrate(o);
    }

    if (cmd == "--help" || cmd == "-h" || cmd == "help") {
        usage();
        return 0;
    }
    std::fprintf(stderr, "Ukendt kommando: %s\n", cmd.c_str());
    usage();
    return 2;
}
