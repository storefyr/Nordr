// ============================================================================
//  Nordr — iio.cpp: se iio.hpp. Scan kører i bevogtet child (runGuarded), så
//  et hængt sysfs-kald aldrig kan fryse værktøjet; read() er ikke-blokerende
//  (min. 10 ms mellem læsninger — pacing ligger hos kalderen).
// ============================================================================
#include "iio.hpp"

#include <cstdlib>

#include <dirent.h>

#include "common.hpp"
#include "guard.hpp"

namespace nordr {
namespace {

std::string defaultRoot(const std::string& root) {
    if (!root.empty()) return root;
    if (const char* env = ::getenv("NORDR_IIO_ROOT")) return env;
    return "/sys/bus/iio/devices";
}

// Kører inde i runGuarded-child'en: skriver én linje pr. device:
// "<dir>|<name>|<scale>|<offset>|<freq>".
void scanTo(int fd, const std::string& prefix, const std::string& root) {
    DIR* d = ::opendir(root.c_str());
    if (!d) return;
    struct dirent* e;
    while ((e = ::readdir(d)) != nullptr) {
        const std::string n = e->d_name;
        if (n.rfind("iio:device", 0) != 0) continue;
        const std::string dir = root + "/" + n;
        if (!exists(dir + "/" + prefix + "_x_raw") || !exists(dir + "/" + prefix + "_y_raw") ||
            !exists(dir + "/" + prefix + "_z_raw"))
            continue;
        std::string name;
        readFileString(dir + "/name", name);
        double scale = 1.0, offset = 0.0, freq = 0.0;
        readFileDouble(dir + "/" + prefix + "_scale", scale);
        if (scale <= 0.0) scale = 1.0;
        readFileDouble(dir + "/" + prefix + "_offset", offset);
        if (!readFileDouble(dir + "/" + prefix + "_sampling_frequency", freq))
            readFileDouble(dir + "/sampling_frequency", freq);
        ::dprintf(fd, "%s|%s|%.10g|%.10g|%.10g\n", dir.c_str(), name.c_str(), scale, offset, freq);
    }
    ::closedir(d);
}

class IioSource : public IVecSource {
public:
    IioSource(std::string prefix, std::string root)
        : prefix_(std::move(prefix)), root_(defaultRoot(std::move(root))) {}

    std::string name() const override { return "iio"; }
    std::string detail() const override { return devDir_ + " (" + prefix_ + "_raw * scale)"; }

    bool open() override {
        std::string result;
        if (!detail::runGuarded([this](int fd) { scanTo(fd, prefix_, root_); }, 2000, result)) {
            log("WARN", "iio: scan nåede ikke at svare inden for 2000 ms — giver pænt op");
            return false;
        }
        char dirBuf[512] = {0};
        char nameBuf[128] = {0};
        double scale = 1.0, offset = 0.0, freq = 0.0;
        if (std::sscanf(result.c_str(), "%511[^|]|%127[^|]|%lf|%lf|%lf", dirBuf, nameBuf, &scale,
                        &offset, &freq) < 1 ||
            dirBuf[0] == '\0') {
            log("WARN", "iio: fandt ingen iio:device* med " + prefix_ + "_{x,y,z}_raw i " + root_);
            return false;
        }
        devDir_ = dirBuf;
        name_ = nameBuf;
        scale_ = scale;
        offset_ = offset;
        freq_ = freq;
        log("INFO", "iio: bruger " + devDir_ + " name=\"" + name_ + "\" scale=" +
                        std::to_string(scale_) + " offset=" + std::to_string(offset_) +
                        (freq_ > 0 ? " sampling=" + std::to_string(freq_) + "Hz" : ""));
        return true;
    }

    bool read(Sample& out, int timeoutMs) override {
        (void)timeoutMs;
        const double now = nowSec();
        if (now - lastRead_ < 0.010) return false;  // ikke-blokerende
        lastRead_ = now;
        double rx = 0, ry = 0, rz = 0;
        if (!readFileDouble(devDir_ + "/" + prefix_ + "_x_raw", rx) ||
            !readFileDouble(devDir_ + "/" + prefix_ + "_y_raw", ry) ||
            !readFileDouble(devDir_ + "/" + prefix_ + "_z_raw", rz))
            return false;
        out = {now, {rx * scale_ + offset_, ry * scale_ + offset_, rz * scale_ + offset_}};
        return true;
    }

    void close() override {}

private:
    std::string prefix_;
    std::string root_;
    std::string devDir_;
    std::string name_;
    double scale_ = 1.0, offset_ = 0.0, freq_ = 0.0;
    double lastRead_ = 0.0;
};

}  // namespace

std::vector<IioDeviceInfo> scanIio(const std::string& prefix, const std::string& root) {
    std::vector<IioDeviceInfo> out;
    std::string result;
    const std::string r = defaultRoot(root);
    if (!detail::runGuarded([&](int fd) { scanTo(fd, prefix, r); }, 2000, result)) {
        log("WARN", "iio-scan: nåede ikke at svare inden for 2000 ms (" + r + ")");
        return out;
    }
    size_t pos = 0;
    while (pos < result.size()) {
        const size_t nl = result.find('\n', pos);
        const std::string line = result.substr(pos, nl == std::string::npos ? std::string::npos : nl - pos);
        pos = (nl == std::string::npos) ? result.size() : nl + 1;
        IioDeviceInfo info;
        char nameBuf[128] = {0};
        char dirBuf[512] = {0};
        double freq = 0.0;
        if (std::sscanf(line.c_str(), "%511[^|]|%127[^|]|%lf|%lf|%lf", dirBuf, nameBuf,
                        &info.scale, &info.offset, &freq) >= 4 && dirBuf[0]) {
            info.dir = dirBuf;
            info.name = nameBuf;
            info.samplingHz = freq;
            info.hasFreq = freq > 0.0;
            out.push_back(info);
        }
    }
    return out;
}

std::unique_ptr<IVecSource> makeIioSource(const std::string& prefix, const std::string& root) {
    return std::unique_ptr<IVecSource>(new IioSource(prefix, root));
}

}  // namespace nordr
