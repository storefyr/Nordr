// ============================================================================
//  Nordr — source.cpp: fil-kilde (replay) til test og sammenligning.
// ============================================================================
#include "source.hpp"

#include <cerrno>

#include <poll.h>

#include "guard.hpp"

namespace nordr {
namespace {

class FileSource : public IVecSource {
public:
    FileSource(std::string path, bool loop) : path_(std::move(path)), loop_(loop) {}
    std::string name() const override { return "file"; }
    std::string detail() const override { return path_ + (loop_ ? " (loop)" : ""); }

    bool open() override {
        // Åbningen sker i en bevogtet child (openGuarded, fd via SCM_RIGHTS) —
        // et hængt open() kan aldrig fryse værktøjet.
        fd_ = detail::openGuarded(path_.c_str(), O_RDONLY, 2000);
        if (fd_ < 0) {
            log("WARN", "file: kan ikke åbne " + path_ + " (bevogtet, timeout/fejl)");
            return false;
        }
        return true;
    }

    bool read(Sample& out, int timeoutMs) override {
        if (fd_ < 0) return false;
        for (;;) {
            const size_t nl = buf_.find('\n');
            if (nl != std::string::npos) {
                std::string line = buf_.substr(0, nl);
                buf_.erase(0, nl + 1);
                if (line.empty() || line[0] == '#') continue;
                double a = 0, b = 0, c = 0, d = 0;
                const int got = std::sscanf(line.c_str(), "%lf %lf %lf %lf", &a, &b, &c, &d);
                if (got == 4) { out = {a, {b, c, d}}; return true; }
                if (got == 3) { out = {seq_ / 50.0, {a, b, c}}; ++seq_; return true; }
                continue;
            }
            struct pollfd pfd { fd_, POLLIN, 0 };
            const int r = ::poll(&pfd, 1, timeoutMs);
            if (r <= 0) return false;
            char tmp[4096];
            const ssize_t n = ::read(fd_, tmp, sizeof tmp);
            if (n == 0) {
                if (loop_) {
                    ::lseek(fd_, 0, SEEK_SET);
                    buf_.clear();
                    continue;
                }
                return false;
            }
            if (n < 0) {
                if (errno == EINTR) continue;
                return false;
            }
            buf_.append(tmp, static_cast<size_t>(n));
        }
    }

    void close() override {
        if (fd_ >= 0) { ::close(fd_); fd_ = -1; }
    }

private:
    std::string path_;
    bool loop_;
    int fd_ = -1;
    std::string buf_;
    unsigned long long seq_ = 0;
};

}  // namespace

std::unique_ptr<IVecSource> makeFileSource(const std::string& path, bool loop) {
    return std::unique_ptr<IVecSource>(new FileSource(path, loop));
}

}  // namespace nordr
