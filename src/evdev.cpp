// ============================================================================
//  Nordr — evdev.cpp: se evdev.hpp. Kun de nødvendige dele af den
//  årtusindstabile input-ABI defineres lokalt (så cross-build ikke behøver
//  kernel-headers). Probe + open kører i bevogtede children.
// ============================================================================
#include "evdev.hpp"

#include <cstdint>
#include <cstring>

#include <fcntl.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/time.h>
#include <unistd.h>

#include "common.hpp"
#include "guard.hpp"

namespace nordr {
namespace {

struct InputEvent {
    struct timeval time;
    std::uint16_t type;
    std::uint16_t code;
    std::int32_t value;
};

struct AbsInfo {
    std::int32_t value;
    std::int32_t minimum;
    std::int32_t maximum;
    std::int32_t fuzz;
    std::int32_t flat;
    std::int32_t resolution;
};

constexpr std::uint16_t kEvSyn = 0x00;
constexpr std::uint16_t kEvAbs = 0x03;
constexpr std::uint16_t kSynReport = 0x00;
constexpr std::uint16_t kAbsX = 0x00;
constexpr std::uint16_t kAbsY = 0x01;
constexpr std::uint16_t kAbsZ = 0x02;

// Kører inde i runGuarded-child'en: skriver én linje pr. event-node:
// "<path>|<name>|<hasAbsXyz 0/1>|<resX>|<resY>|<resZ>".
void scanTo(int fd) {
    for (int i = 0; i < 64; ++i) {
        char p[64];
        std::snprintf(p, sizeof p, "/dev/input/event%d", i);
        const int f = ::open(p, O_RDONLY | O_CLOEXEC);
        if (f < 0) continue;
        char name[256] = {0};
        const unsigned long reqName = _IOC(_IOC_READ, 'E', 0x06, sizeof name);
        const bool hasName = ::ioctl(f, reqName, name) >= 0;
        unsigned char evbits[16] = {0};
        const unsigned long reqEv = _IOC(_IOC_READ, 'E', 0x20, sizeof evbits);
        const bool hasEv = ::ioctl(f, reqEv, evbits) >= 0;
        const bool hasAbs = hasEv && ((evbits[kEvAbs / 8] >> (kEvAbs % 8)) & 1);
        unsigned char absbits[16] = {0};
        const bool hasAbsBits = hasAbs && ::ioctl(f, _IOC(_IOC_READ, 'E', 0x20 + kEvAbs, sizeof absbits)) >= 0;
        const auto has = [&](int code) {
            return hasAbsBits && ((absbits[code / 8] >> (code % 8)) & 1);
        };
        const bool xyz = has(kAbsX) && has(kAbsY) && has(kAbsZ);
        AbsInfo ai{};
        double rx = 1, ry = 1, rz = 1;
        if (xyz) {
            if (::ioctl(f, _IOC(_IOC_READ, 'E', 0x40 + kAbsX, sizeof ai), &ai) >= 0 && ai.resolution > 0)
                rx = ai.resolution;
            if (::ioctl(f, _IOC(_IOC_READ, 'E', 0x40 + kAbsY, sizeof ai), &ai) >= 0 && ai.resolution > 0)
                ry = ai.resolution;
            if (::ioctl(f, _IOC(_IOC_READ, 'E', 0x40 + kAbsZ, sizeof ai), &ai) >= 0 && ai.resolution > 0)
                rz = ai.resolution;
        }
        ::dprintf(fd, "%s|%s|%d|%.10g|%.10g|%.10g\n", p, hasName ? name : "ukendt", xyz ? 1 : 0, rx, ry,
                  rz);
        ::close(f);
    }
}

// Kører inde i runGuarded-child'en: prob én given node (eller første
// mag-agtige med ABS xyz) og skriv "<path>|<resX>|<resY>|<resZ>|<name>".
void probeTo(int fd, const std::string& wantDevice) {
    const auto probeOne = [&](const std::string& path) -> bool {
        const int f = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
        if (f < 0) return false;
        char name[256] = {0};
        const bool hasName = ::ioctl(f, _IOC(_IOC_READ, 'E', 0x06, sizeof name), name) >= 0;
        unsigned char evbits[16] = {0};
        const bool hasEv = ::ioctl(f, _IOC(_IOC_READ, 'E', 0x20, sizeof evbits), evbits) >= 0;
        const bool hasAbs = hasEv && ((evbits[kEvAbs / 8] >> (kEvAbs % 8)) & 1);
        unsigned char absbits[16] = {0};
        const bool hasAbsBits =
            hasAbs && ::ioctl(f, _IOC(_IOC_READ, 'E', 0x20 + kEvAbs, sizeof absbits), absbits) >= 0;
        const auto has = [&](int code) {
            return hasAbsBits && ((absbits[code / 8] >> (code % 8)) & 1);
        };
        const bool xyz = has(kAbsX) && has(kAbsY) && has(kAbsZ);
        const bool magLike = hasName && containsNoCase(name, "mag");
        if (!wantDevice.empty() ? !xyz : (!xyz || !magLike)) {
            ::close(f);
            return false;
        }
        AbsInfo ai{};
        double rx = 1, ry = 1, rz = 1;
        if (::ioctl(f, _IOC(_IOC_READ, 'E', 0x40 + kAbsX, sizeof ai), &ai) >= 0 && ai.resolution > 0)
            rx = ai.resolution;
        if (::ioctl(f, _IOC(_IOC_READ, 'E', 0x40 + kAbsY, sizeof ai), &ai) >= 0 && ai.resolution > 0)
            ry = ai.resolution;
        if (::ioctl(f, _IOC(_IOC_READ, 'E', 0x40 + kAbsZ, sizeof ai), &ai) >= 0 && ai.resolution > 0)
            rz = ai.resolution;
        ::close(f);
        ::dprintf(fd, "%s|%.10g|%.10g|%.10g|%s\n", path.c_str(), rx, ry, rz,
                  hasName ? name : "ukendt");
        return true;
    };
    if (!wantDevice.empty()) {
        probeOne(wantDevice);
        return;
    }
    for (int i = 0; i < 64; ++i) {
        char p[64];
        std::snprintf(p, sizeof p, "/dev/input/event%d", i);
        if (probeOne(p)) return;
    }
}

class EvdevSource : public IVecSource {
public:
    explicit EvdevSource(std::string wantDevice) : wantDevice_(std::move(wantDevice)) {}
    std::string name() const override { return "evdev"; }
    std::string detail() const override { return device_ + " (\"" + devName_ + "\")"; }

    bool open() override {
        std::string result;
        if (!detail::runGuarded([this](int fd) { probeTo(fd, wantDevice_); }, 2000, result)) {
            log("WARN", "evdev: probe nåede ikke at svare inden for 2000 ms — giver pænt op");
            return false;
        }
        char pathBuf[128] = {0};
        char nameBuf[256] = {0};
        double rx = 1, ry = 1, rz = 1;
        if (std::sscanf(result.c_str(), "%127[^|]|%lf|%lf|%lf|%255[^\n]", pathBuf, &rx, &ry, &rz,
                        nameBuf) < 4 ||
            pathBuf[0] == '\0') {
            log("WARN", "evdev: fandt ingen magnetometer-node i /dev/input/event*");
            return false;
        }
        rx_ = rx > 0 ? rx : 1.0;
        ry_ = ry > 0 ? ry : 1.0;
        rz_ = rz > 0 ? rz : 1.0;
        device_ = pathBuf;
        devName_ = nameBuf;
        fd_ = detail::openGuarded(device_.c_str(), O_RDONLY | O_NONBLOCK, 2000);
        if (fd_ < 0) {
            log("WARN", "evdev: kan ikke åbne " + device_ + " (bevogtet, timeout/fejl)");
            return false;
        }
        log("INFO", "evdev: åbnede " + device_ + " (\"" + devName_ + "\")");
        return true;
    }

    bool read(Sample& out, int timeoutMs) override {
        if (fd_ < 0) return false;
        for (;;) {
            while (leftover_.size() >= sizeof(InputEvent)) {
                InputEvent ev;
                std::memcpy(&ev, leftover_.data(), sizeof ev);
                leftover_.erase(0, sizeof ev);
                if (ev.type == kEvAbs) {
                    const double r = ev.code == kAbsX ? rx_ : ev.code == kAbsY ? ry_ : rz_;
                    const double v = static_cast<double>(ev.value) / r;
                    if (ev.code == kAbsX) { x_ = v; haveX_ = true; }
                    else if (ev.code == kAbsY) { y_ = v; haveY_ = true; }
                    else if (ev.code == kAbsZ) { z_ = v; haveZ_ = true; }
                    anyAbs_ = true;
                } else if (ev.type == kEvSyn && ev.code == kSynReport && anyAbs_) {
                    out.t = static_cast<double>(ev.time.tv_sec) +
                            static_cast<double>(ev.time.tv_usec) / 1.0e6;
                    out.v = {x_, y_, z_};
                    haveX_ = haveY_ = haveZ_ = anyAbs_ = false;
                    return true;
                }
            }
            struct pollfd pfd { fd_, POLLIN, 0 };
            const int r = ::poll(&pfd, 1, timeoutMs);
            if (r <= 0) return false;
            char tmp[4096];
            const ssize_t n = ::read(fd_, tmp, sizeof tmp);
            if (n <= 0) return false;
            leftover_.append(tmp, static_cast<size_t>(n));
        }
    }

    void close() override {
        if (fd_ >= 0) { ::close(fd_); fd_ = -1; }
    }

private:
    std::string wantDevice_;
    int fd_ = -1;
    std::string device_, devName_;
    std::string leftover_;
    double rx_ = 1, ry_ = 1, rz_ = 1;
    bool haveX_ = false, haveY_ = false, haveZ_ = false, anyAbs_ = false;
    double x_ = 0, y_ = 0, z_ = 0;
};

}  // namespace

std::vector<EvdevInfo> scanEvdev() {
    std::vector<EvdevInfo> out;
    std::string result;
    if (!detail::runGuarded([](int fd) { scanTo(fd); }, 2000, result)) {
        log("WARN", "evdev-scan: nåede ikke at svare inden for 2000 ms");
        return out;
    }
    size_t pos = 0;
    while (pos < result.size()) {
        const size_t nl = result.find('\n', pos);
        const std::string line =
            result.substr(pos, nl == std::string::npos ? std::string::npos : nl - pos);
        pos = (nl == std::string::npos) ? result.size() : nl + 1;
        EvdevInfo info;
        char pathBuf[128] = {0};
        char nameBuf[256] = {0};
        int xyz = 0;
        if (std::sscanf(line.c_str(), "%127[^|]|%255[^|]|%d|%lf|%lf|%lf", pathBuf, nameBuf, &xyz,
                        &info.resX, &info.resY, &info.resZ) >= 3 &&
            pathBuf[0]) {
            info.path = pathBuf;
            info.name = nameBuf;
            info.hasAbsXyz = xyz != 0;
            if (info.resX <= 0) info.resX = 1;
            if (info.resY <= 0) info.resY = 1;
            if (info.resZ <= 0) info.resZ = 1;
            info.magLike = containsNoCase(info.name, "mag");
            out.push_back(info);
        }
    }
    return out;
}

std::unique_ptr<IVecSource> makeEvdevSource(const std::string& wantDevice) {
    return std::unique_ptr<IVecSource>(new EvdevSource(wantDevice));
}

}  // namespace nordr
