// ============================================================================
//  Nordr — gui_main.cpp: nordr-kompas-diag-gui
//
//  Lille SDL2/SDL2_ttf-GUI (software-renderet via SDL_GetWindowSurface +
//  SDL_UpdateWindowSurface — samme wl_shm-sti som Fastgrundr, ingen GPU).
//  Ved klik på app-ikonet køres `nordr-kompas-diag rapport` som child-proces,
//  og den kompakte rapport vises i vinduet (auto-scroll, tap lukker).
//
//  Bemærk (sprogreglens tvangne undtagelse): hvis DejaVu-fonten ikke findes
//  på enheden, tegnes linjer som streger — så virker ikonet stadig.
//  Bygges kun når pkg-config finder sdl2 + SDL2_ttf (CI cross-build gør).
// ============================================================================
#include <SDL.h>
#include <SDL_ttf.h>

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <csignal>
#include <cstring>
#include <ctime>
#include <string>
#include <vector>

#include <fcntl.h>
#include <poll.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include "scan.hpp"

namespace {

constexpr int kFontSize = 26;

std::vector<std::string> splitLines(const std::string& buf, std::string& rest) {
    std::vector<std::string> out;
    std::string all = rest + buf;
    size_t pos = 0;
    while (pos < all.size()) {
        const size_t nl = all.find('\n', pos);
        if (nl == std::string::npos) break;
        out.push_back(all.substr(pos, nl - pos));
        pos = nl + 1;
    }
    rest = all.substr(pos);
    return out;
}

constexpr SDL_Rect buttonRect(const SDL_Surface* surf) {
    return SDL_Rect{24, surf->h - 110, surf->w - 48, 56};
}

void drawText(SDL_Surface* surf, TTF_Font* font, const std::string& text, int x, int y,
              SDL_Color fg) {
    if (!font) {
        SDL_Rect r{x, y + 8, static_cast<int>(text.size()) * 8, 4};
        SDL_FillRect(surf, &r, SDL_MapRGB(surf->format, fg.r, fg.g, fg.b));
        return;
    }
    SDL_Surface* ts = TTF_RenderUTF8_Blended(font, text.c_str(), fg);
    if (!ts) return;
    SDL_Rect dst{x, y, ts->w, ts->h};
    SDL_BlitSurface(ts, nullptr, surf, &dst);
    SDL_FreeSurface(ts);
}

}  // namespace

int main(int argc, char** argv) {
    (void)argc;
    (void)argv;
    // Samme opstart som Fastgrundr's dual_path_smoke (virker på Jolla Phone 2026):
    // tving Wayland-backend når WAYLAND_DISPLAY er sat — ellers probede SDL andre
    // drivere og døde med "invalid handle: (nil)".
    if (std::getenv("WAYLAND_DISPLAY") != nullptr)
        SDL_SetHint(SDL_HINT_VIDEODRIVER, "wayland");
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_TIMER) != 0) {
        std::fprintf(stderr, "[nordr-gui] SDL_Init fejlede: %s\n", SDL_GetError());
        return 1;
    }
    TTF_Init();
    constexpr int kWindowWidth = 540;   // portræt-format (som Fastgrundr)
    constexpr int kWindowHeight = 960;
    SDL_Window* win = SDL_CreateWindow("Nordr kompasdiagnostik", SDL_WINDOWPOS_UNDEFINED,
                                       SDL_WINDOWPOS_UNDEFINED, kWindowWidth, kWindowHeight,
                                       SDL_WINDOW_SHOWN);
    if (!win) {
        std::fprintf(stderr, "[nordr-gui] SDL_CreateWindow fejlede: %s\n", SDL_GetError());
        return 1;
    }
    SDL_Surface* surf = SDL_GetWindowSurface(win);
    if (!surf) {
        std::fprintf(stderr, "[nordr-gui] SDL_GetWindowSurface fejlede: %s\n", SDL_GetError());
        return 1;
    }

    TTF_Font* font = nullptr;
    for (const char* p : {"/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
                          "/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf",
                          "/usr/share/fonts/dejavu/DejaVuSans.ttf"}) {
        font = TTF_OpenFont(p, kFontSize);
        if (font) break;
    }
    if (!font) std::fprintf(stderr, "[nordr-gui] ingen DejaVu-font — tegner streger\n");

    // Kør rapporten i en forked child (IKKE execl — sailjail begrænser exec
    // af andre binære; fork af egen proces er tilladt) og fang stdout+stderr
    // på et pipe.
    int fds[2];
    if (::pipe(fds) != 0) return 1;
    const pid_t pid = ::fork();
    if (pid == 0) {
        ::close(fds[0]);
        ::dup2(fds[1], STDOUT_FILENO);
        ::dup2(fds[1], STDERR_FILENO);
        ::close(fds[1]);
        const int rc = nordr::runRapport();
        ::_exit(rc);
    }
    ::close(fds[1]);
    ::fcntl(fds[0], F_SETFL, O_NONBLOCK);

    std::vector<std::string> lines;
    std::string rest;
    {
        // Tidsstemplet start-overskrift adskiller denne kørsel fra evt. tidligere.
        char tbuf[32] = {0};
        const std::time_t now = std::time(nullptr);
        std::strftime(tbuf, sizeof tbuf, "%Y-%m-%d %H:%M:%S", std::localtime(&now));
        lines.push_back(std::string("== Nordr kørsel start ") + tbuf + " ==");
    }
    bool childDone = false;
    bool doneNoted = false;
    bool copied = false;
    bool running = true;
    bool holderStarted = false;

    // Rapporten skrives altid til /tmp og — hvis stien er skrivbar — også til
    // Android-containerens delte lager, så en Android-app kan nå filen.
    auto writeAllFiles = [&](const std::string& full) -> std::string {
        std::string ok = "/tmp/nordr-rapport.txt";
        if (FILE* f = std::fopen("/tmp/nordr-rapport.txt", "w")) {
            std::fputs(full.c_str(), f);
            std::fclose(f);
        }
        const char* home = std::getenv("HOME");
        if (home != nullptr) {
            const std::string h = home;
            const std::string p1 = h + "/android_storage/Download/nordr-rapport.txt";
            const std::string p2 = h + "/Documents/nordr-rapport.txt";
            if (FILE* f = std::fopen(p1.c_str(), "w")) {
                std::fputs(full.c_str(), f);
                std::fclose(f);
                ok += ", " + p1;
            }
            if (FILE* f = std::fopen(p2.c_str(), "w")) {
                std::fputs(full.c_str(), f);
                std::fclose(f);
                ok += ", " + p2;
            }
        }
        if (FILE* f = std::fopen("/sdcard/Download/nordr-rapport.txt", "w")) {
            std::fputs(full.c_str(), f);
            std::fclose(f);
            ok += ", /sdcard/Download/nordr-rapport.txt";
        }
        return ok;
    };

    // Holder-child arver samme wl-forbindelse som SDL og besvarer fortsat
    // clipboard-forespørgsler, så udklipsholderen overlever at Nordr lukkes
    // (ellers dør teksten når appen lukkes, og paste giver ingenting).
    auto startClipboardHolder = [&]() {
        if (FILE* pf = std::fopen("/tmp/nordr-udklipsholder.pid", "r")) {
            int oldpid = 0;
            if (std::fscanf(pf, "%d", &oldpid) == 1 && oldpid > 1) ::kill(oldpid, SIGTERM);
            std::fclose(pf);
        }
        const pid_t h = ::fork();
        if (h == 0) {
            ::setsid();
            const int dn = ::open("/dev/null", O_RDWR);
            if (dn >= 0) {
                ::dup2(dn, STDIN_FILENO);
                ::dup2(dn, STDOUT_FILENO);
                ::dup2(dn, STDERR_FILENO);
                if (dn > STDERR_FILENO) ::close(dn);
            }
            if (!childDone) ::close(fds[0]);
            const int secs = 900;
            for (int i = 0; i < secs * 10; ++i) {
                SDL_Event e;
                while (SDL_PollEvent(&e)) {}
                SDL_Delay(100);
            }
            ::_exit(0);
        }
        if (h > 0) {
            holderStarted = true;
            if (FILE* pf = std::fopen("/tmp/nordr-udklipsholder.pid", "w")) {
                std::fprintf(pf, "%d\n", static_cast<int>(h));
                std::fclose(pf);
            }
        }
    };

    // Kopier KUN ved eksplicit knaptryk — udklipsholderen røres aldrig af
    // sig selv, så eksisterende indhold ikke kan blive overskrevet ved en fejl.
    auto copyReport = [&]() {
        std::string full;
        for (const auto& l : lines) { full += l; full += '\n'; }
        full += rest;
        const int rc = SDL_SetClipboardText(full.c_str());
        std::fprintf(stderr, "[nordr-gui] knaptryk — SDL_SetClipboardText rc=%d len=%zu\n", rc,
                     full.size());
        const std::string files = writeAllFiles(full);
        if (rc == 0) startClipboardHolder();
        copied = true;
        lines.push_back("[nordr-gui] knaptryk: rc=" + std::to_string(rc) +
                        (rc == 0 ? " OK — udklipsholder holdes i live 15 min" : " FEJL") +
                        "; fil: " + files);
    };

    while (running) {
        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            if (ev.type == SDL_QUIT) running = false;
            if (ev.type == SDL_WINDOWEVENT && ev.window.event == SDL_WINDOWEVENT_SIZE_CHANGED)
                surf = SDL_GetWindowSurface(win);  // genhent ved resize (som Fastgrundr)
            // Kun knappen reagerer på tryk; resten af skærmen ignoreres, og
            // appen lukkes kun via lipsticks kant-swipe (SDL_QUIT) eller ESC.
            if (ev.type == SDL_MOUSEBUTTONDOWN || ev.type == SDL_FINGERDOWN) {
                int tx = 0, ty = 0;
                if (ev.type == SDL_MOUSEBUTTONDOWN) { tx = ev.button.x; ty = ev.button.y; }
                else { tx = static_cast<int>(ev.tfinger.x * surf->w);
                       ty = static_cast<int>(ev.tfinger.y * surf->h); }
                const SDL_Rect btn = buttonRect(surf);
                if (tx >= btn.x && tx < btn.x + btn.w && ty >= btn.y && ty < btn.y + btn.h)
                    copyReport();
            }
            if (ev.type == SDL_KEYDOWN && ev.key.keysym.sym == SDLK_ESCAPE) running = false;
        }
        struct pollfd pfd { fds[0], POLLIN, 0 };
        if (!childDone && ::poll(&pfd, 1, 30) > 0) {
            char tmp[8192];
            const ssize_t n = ::read(fds[0], tmp, sizeof tmp);
            if (n > 0) {
                auto newLines = splitLines(std::string(tmp, static_cast<size_t>(n)), rest);
                for (auto& l : newLines) lines.push_back(std::move(l));
            } else if (n == 0) {
                childDone = true;
                ::close(fds[0]);
            } else if (errno != EAGAIN && errno != EWOULDBLOCK) {
                childDone = true;
                ::close(fds[0]);
            }
        }
        if (childDone && !doneNoted) {
            // Kun filerne skrives automatisk — udklipsholderen venter på knaptryk.
            doneNoted = true;
            std::string full;
            for (const auto& l : lines) { full += l; full += '\n'; }
            full += rest;
            writeAllFiles(full);
            lines.push_back("[nordr-gui] rapport færdig — tryk KOPIER RAPPORT for at kopiere");
        }
        // (child høstes efter løkken — se nedenfor)

        // Tegn: mørk baggrund, titel, seneste linjer der kan være, fodnote.
        SDL_FillRect(surf, nullptr, SDL_MapRGB(surf->format, 0x16, 0x22, 0x2E));
        const SDL_Color fg{0xD8, 0xE6, 0xF3, 255};
        const SDL_Color red{0xE2, 0x57, 0x4C, 255};
        const int lineH = font ? TTF_FontHeight(font) + 6 : 18;
        drawText(surf, font, "Nordr kompasdiagnostik", 24, 16, fg);
        SDL_Rect sep{24, 16 + lineH + 4, surf->w - 48, 2};
        SDL_FillRect(surf, &sep, SDL_MapRGB(surf->format, 0x3E, 0x5A, 0x78));
        const int maxLines = (surf->h - 210) / lineH;
        size_t begin = lines.size() > static_cast<size_t>(maxLines)
                           ? lines.size() - static_cast<size_t>(maxLines)
                           : 0;
        int y = 16 + lineH + 16;
        for (size_t i = begin; i < lines.size(); ++i) {
            const bool bad = lines[i].find("FEJL") != std::string::npos ||
                             lines[i].find("FATAL") != std::string::npos;
            drawText(surf, font, lines[i], 24, y, bad ? red : fg);
            y += lineH;
        }
        drawText(surf, font,
                 childDone ? "Færdig — luk med kant-swipe" : "Kører diagnostik ...",
                 24, surf->h - 150, SDL_Color{0x8D, 0xA9, 0xC4, 255});
        // Kopier-knap nederst.
        const SDL_Rect btn = buttonRect(surf);
        SDL_FillRect(surf, &btn, copied ? SDL_MapRGB(surf->format, 0x2E, 0x7D, 0x46)
                                        : SDL_MapRGB(surf->format, 0xE2, 0x57, 0x4C));
        drawText(surf, font, copied ? "KOPIERET!" : "KOPIER RAPPORT", btn.x + 20, btn.y + 14,
                 SDL_Color{0xFF, 0xFF, 0xFF, 255});
        SDL_UpdateWindowSurface(win);
        SDL_Delay(30);
    }
    if (!childDone) {
        ::kill(pid, SIGKILL);
        ::close(fds[0]);
    }
    int st = 0;
    ::waitpid(pid, &st, 0);
    if (holderStarted) {
        // Luk vinduet normalt, men behold wl-forbindelsen i live via holder-child:
        // _exit uden SDL_Quit, så SDL ikke destruerer wl_data_source.
        SDL_DestroyWindow(win);
        ::_exit(0);
    }
    if (lines.empty())
        lines.push_back("rapport gav ingen output (child exit=" +
                        std::to_string(WIFEXITED(st) ? WEXITSTATUS(st) : -1) + ")");
    if (font) TTF_CloseFont(font);
    TTF_Quit();
    SDL_DestroyWindow(win);
    SDL_Quit();
    return 0;
}
