// ============================================================================
//  Nordr — kompasdiagnostik til Jolla Phone 2026 (Sailfish OS 5.x, aarch64)
//
//  common.hpp — fælles små hjælpere: Vec3/Sample, log, tid, streng-hjælpere.
//  Ingen eksterne afhængigheder (libdbus dlopen'es separat i sensord.cpp).
// ============================================================================
#pragma once

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>

#include <fcntl.h>
#include <unistd.h>

namespace nordr {

struct Vec3 {
    double x = 0.0, y = 0.0, z = 0.0;
};

struct Sample {
    double t = 0.0;
    Vec3 v;
};

inline double nowSec() {
    using namespace std::chrono;
    return duration_cast<duration<double>>(steady_clock::now().time_since_epoch()).count();
}

inline void log(const char* level, const std::string& msg) {
    std::fprintf(stderr, "[nordr][%s] %s\n", level, msg.c_str());
    std::fflush(stderr);
}

inline bool iequals(const char* a, const char* b) {
    if (!a || !b) return false;
    while (*a && *b) {
        char ca = *a, cb = *b;
        if (ca >= 'A' && ca <= 'Z') ca = static_cast<char>(ca - 'A' + 'a');
        if (cb >= 'A' && cb <= 'Z') cb = static_cast<char>(cb - 'A' + 'a');
        if (ca != cb) return false;
        ++a;
        ++b;
    }
    return *a == *b;
}

inline bool containsNoCase(const std::string& hay, const std::string& needle) {
    if (needle.empty() || needle.size() > hay.size()) return false;
    for (size_t i = 0; i + needle.size() <= hay.size(); ++i) {
        size_t j = 0;
        for (; j < needle.size(); ++j) {
            char a = hay[i + j], b = needle[j];
            if (a >= 'A' && a <= 'Z') a = static_cast<char>(a - 'A' + 'a');
            if (b >= 'A' && b <= 'Z') b = static_cast<char>(b - 'A' + 'a');
            if (a != b) break;
        }
        if (j == needle.size()) return true;
    }
    return false;
}

inline bool exists(const std::string& path) {
    return ::access(path.c_str(), R_OK) == 0;
}

inline bool readFileDouble(const std::string& path, double& out) {
    const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) return false;
    char buf[64] = {0};
    const ssize_t n = ::read(fd, buf, sizeof buf - 1);
    ::close(fd);
    if (n <= 0) return false;
    return std::sscanf(buf, "%lf", &out) == 1;
}

inline bool readFileString(const std::string& path, std::string& out) {
    const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) return false;
    char buf[512] = {0};
    const ssize_t n = ::read(fd, buf, sizeof buf - 1);
    ::close(fd);
    if (n <= 0) return false;
    out.assign(buf, static_cast<size_t>(n));
    while (!out.empty() && (out.back() == '\n' || out.back() == '\r' || out.back() == ' '))
        out.pop_back();
    return true;
}

inline double norm360(double deg) {
    double d = std::fmod(deg, 360.0);
    if (d < 0.0) d += 360.0;
    return d;
}

}  // namespace nordr
