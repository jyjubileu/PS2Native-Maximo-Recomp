// EVOLUTION E5b-T: the paths of an EE live upgrade that tests/ee_live_upgrade.cpp does not reach, measured before anything is changed.
//
// No game and no disc. The made-up program of ee_live_upgrade.cpp: A follows a return (found by the image scan), B is named only by a
// miss, C only by a pointer in memory. With `window` the program declares 0x00300000 as a code window (a PT_LOAD without file contents,
// executable), so that ee_live.cpp watches it and translates it in the background when it settles (watch_windows, start_background).
// One process is one session; a phase reports what it sees and does not judge it (exit 0 = measured, 2 = a timeout or a setup problem,
// 77 = no C++ compiler). The script dados\e5bt_fases.ps1 runs the phases in order with their own caches and keeps the logs.
//
//   ps2eeliveupgradepathstest <phase> <cache> [game folder]
//     f1  no window: miss B, wait for the quick library and its upgrade (the path ee_live_upgrade.cpp checks; the control)
//     f2  window: no miss; the window settles, the quick library is made in the background, then its upgrade (finish_background)
//     s1  window: miss B (run with PS2_EE_LIVE_BG=0, so no upgrade starts); the quick library and its marker are left in the cache
//     s2  window: a new session on that cache; the image comes back, settles, the upgrade of the earlier quick library is made
//     s3  window: a new session again: what is served from the cache before any miss, then a few seconds of watching
//     b1  window: no miss; the background quick library only, then the session ends (F2b: s2 and s3 follow, with B added to entries.txt)
#include "ps2/ee_live.hpp"
#include "ps2/generated.hpp"
#include "ps2/memory.hpp"
#include "ps2/system.hpp"

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;

namespace {
constexpr std::uint32_t kBase = 0x00300000;
constexpr std::uint32_t kA = kBase + 0x008, kB = kBase + 0x200, kC = kBase + 0x300;
constexpr std::uint32_t kPointer = 0x00200000;
constexpr double kTimeout = 180.0;   // seconds for one wait; a compile here takes well under one

void put(std::vector<std::uint8_t> &out, std::size_t at, std::uint32_t v) {
    if (out.size() < at + 4) out.resize(at + 4);
    std::memcpy(out.data() + at, &v, 4);
}

// The program of ee_live_upgrade.cpp ("jr ra; nop" at 0x00100000), with a second header for the window when asked.
std::vector<std::uint8_t> program(bool window) {
    std::vector<std::uint8_t> e(0x200, 0);
    const std::uint8_t ident[] = {0x7F, 'E', 'L', 'F', 1, 1, 1};
    std::memcpy(e.data(), ident, sizeof ident);
    const auto h16 = [&](std::size_t at, std::uint16_t v) { std::memcpy(e.data() + at, &v, 2); };
    const std::uint16_t headers = window ? 2 : 1;
    h16(16, 2); h16(18, 8);
    put(e, 20, 1);
    put(e, 24, 0x00100000);
    put(e, 28, 52);
    h16(40, 52); h16(42, 32); h16(44, headers);
    const auto load = [&](std::size_t at, std::uint32_t offset, std::uint32_t address, std::uint32_t file, std::uint32_t memory) {
        put(e, at + 0, 1); put(e, at + 4, offset); put(e, at + 8, address); put(e, at + 12, address);
        put(e, at + 16, file); put(e, at + 20, memory); put(e, at + 24, 5);
    };
    load(52, 0x100, 0x00100000, 8, 8);
    if (window) load(84, 0, kBase, 0, 0x4000);   // code the game copies in later (recomp::code_windows)
    put(e, 0x100, 0x03E00008);
    put(e, 0x104, 0);
    return e;
}

// The image of ee_live_upgrade.cpp at kBase and the pointer to C.
void write_image() {
    std::uint8_t *code = ps2::g_ram + kBase;
    const auto word = [&](std::uint32_t at, std::uint32_t v) { std::memcpy(code + (at - kBase), &v, 4); };
    word(kBase + 0x000, 0x03E00008); word(kBase + 0x004, 0);
    const auto function = [&](std::uint32_t at, std::uint32_t n) { word(at, 0x24020000u | n); word(at + 4, 0x03E00008); word(at + 8, 0); };
    function(kA, 1);
    word(kB - 4, 0x7C0F1234);
    function(kB, 2);
    word(kC - 4, 0x7C0F1234);
    function(kC, 3);
    std::memcpy(ps2::g_ram + kPointer, &kC, 4);
}

using Clock = std::chrono::steady_clock;
const Clock::time_point g_began = Clock::now();
double now() { return std::chrono::duration<double>(Clock::now() - g_began).count(); }

// Ticks frames (frame_tick drives the window watch and takes finished background builds in) until `done` or the timeout.
bool tick_until(const std::function<bool()> &done, double timeout = kTimeout) {
    const double until = now() + timeout;
    while (!done()) {
        if (now() > until) return false;
        ps2::ee::live::frame_tick();
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return true;
}

std::string rank_text(std::uint32_t pc) {
    const int r = ps2::serving_rank(pc);
    if (r == 1) return "1(otimizada)";
    if (r == 0) return "0(rapida)";
    return ps2::has_code(pc) ? "-1(codigo sem entrada)" : "-1(indisponivel)";
}

void ranks(const char *when) {
    std::printf("[%7.2fs] %s: A %s, B %s, C %s\n", now(), when, rank_text(kA).c_str(), rank_text(kB).c_str(), rank_text(kC).c_str());
}

// The cache as it is on disk: every library (q after the dash = quick) and every marker with its first line.
void cache_report(const fs::path &cache, const char *when) {
    std::error_code error;
    std::printf("[%7.2fs] cache %s:\n", now(), when);
    for (const auto &e : fs::directory_iterator(cache, error)) {
        const std::string name = e.path().filename().string();
        if (e.is_directory()) { std::printf("    dir  %s\n", name.c_str()); continue; }
        std::string first;
        if (name.ends_with(".mark")) { std::ifstream in(e.path()); std::getline(in, first); }
        std::printf("    %s %s %llu bytes%s%s\n", name.ends_with(".mark") ? "mark" : (name.find('q', 9) != std::string::npos ? "dllq" : "dll "),
                    name.c_str(), static_cast<unsigned long long>(e.file_size(error)), first.empty() ? "" : " | ", first.c_str());
    }
}

// "fast" (quick only), "whole" (the upgrade went in) or "" when the window has no marker.
std::string marker(const fs::path &cache) {
    std::error_code error;
    for (const auto &e : fs::directory_iterator(cache, error))
        if (e.path().extension() == ".mark") {
            std::ifstream in(e.path());
            return in.get() == 'f' ? "fast" : "whole";
        }
    return "";
}

int fail(const char *why) {
    std::printf("SETUP/TIMEOUT: %s\n", why);
    std::fflush(stdout);
    std::_Exit(2);
}
}  // namespace

int main(int argc, char **argv) {
    if (argc < 3) { std::printf("uso: ps2eeliveupgradepathstest <f1|f2|b1|s1|s2|s3> <cache> [pasta do jogo]\n"); return 2; }
    const std::string phase = argv[1];
    const fs::path cache = argv[2];
    const std::string game = argc > 3 ? argv[3] : "";
    const bool window = phase != "f1";
    std::error_code error;
    fs::create_directories(cache, error);
    std::printf("fase %s: cache %s, pasta do jogo %s, janela %s, PS2_EE_LIVE_BG=%s\n", phase.c_str(), cache.string().c_str(), game.empty() ? "(nenhuma)" : game.c_str(),
                window ? "0x00300000" : "(nenhuma)", std::getenv("PS2_EE_LIVE_BG") ? std::getenv("PS2_EE_LIVE_BG") : "(padrao: ligado)");
    cache_report(cache, "antes do start");
    if (!game.empty()) {
        std::ifstream in(fs::path(game) / "entries.txt");
        std::string line;
        std::printf("entries.txt antes:");
        while (std::getline(in, line)) std::printf(" [%s]", line.c_str());
        std::printf("\n");
    }

    ps2::ee::live::start(program(window), cache.string(), game);
    if (!ps2::ee::live::active()) {
        std::printf("SKIP: no C++ compiler found for the live translator\n");
        return 77;
    }
    write_image();
    ranks("logo depois do start e da imagem (cobertura vinda do cache, antes de qualquer miss)");
    std::printf("marcador: %s\n", marker(cache).c_str());

    if (phase == "f1" || phase == "s1") {
        if (ps2::has_code(kB)) return fail("B already has code before the miss");
        const bool ok = ps2::ee::live::translate_missing(kB);
        std::printf("[%7.2fs] translate_missing(B) = %s\n", now(), ok ? "true" : "false");
        ranks("depois do miss em B");
        cache_report(cache, "depois do miss");   // the library was renamed into the cache before it was loaded: whole on disk
        std::printf("marcador: %s\n", marker(cache).c_str());
        if (phase == "s1") {
            // PS2_EE_LIVE_BG=0: queue_upgrade returns at once, so nothing is being built while this session ends.
            std::printf("fim de s1 (sem upgrade em andamento)\n");
            std::fflush(stdout);
            std::_Exit(0);
        }
        if (!tick_until([] { return ps2::serving_rank(kA) == 1 || ps2::serving_rank(kB) == 1; })) return fail("the upgrade of f1 never came");
        tick_until([] { return false; }, 1.0);   // take in anything else that finished
        ranks("depois do upgrade");
    } else if (phase == "f2") {
        // No miss at all: whatever serves the window comes from the watch of settled windows.
        if (!tick_until([] { return ps2::has_code(kA); })) return fail("the window never got a background translation");
        ranks("primeira biblioteca em segundo plano no lugar");
        std::printf("marcador: %s\n", marker(cache).c_str());
        cache_report(cache, "depois da rapida em segundo plano");
        if (!tick_until([] { return ps2::serving_rank(kA) == 1; })) return fail("the upgrade after the background quick library never came");
        tick_until([] { return false; }, 1.0);
        ranks("depois do upgrade (linha 679)");
    } else if (phase == "b1") {
        // F2b, first session: the background quick library only, then the session ends. The upgrade is queued in the same frame_tick
        // that took the quick one in; its library is compiled in a work-* folder and renamed into the cache only when whole, so ending
        // now leaves no part of it in the cache (the next start removes the work-* folder). The script checks that no optimised dll exists.
        if (!tick_until([] { return ps2::has_code(kA); })) return fail("the window never got a background translation");
        ranks("rapida em segundo plano no lugar (fim de b1)");
        std::printf("marcador: %s\n", marker(cache).c_str());
        cache_report(cache, "no fim de b1");
        std::printf("fim da fase b1\n");
        std::fflush(stdout);
        std::_Exit(0);
    } else if (phase == "s2") {
        // The image is back: it settles, start_background finds it covered by a quick library of an earlier session (line 856).
        const std::string before = marker(cache);
        if (before != "fast") std::printf("AVISO: o marcador nao diz 'fast' (%s): o caminho da linha 856 nao sera exercitado\n", before.c_str());
        const bool came = tick_until([] { return ps2::serving_rank(kA) == 1; });
        std::printf("[%7.2fs] upgrade %s\n", now(), came ? "veio" : "NAO veio no tempo limite");
        tick_until([] { return false; }, 1.0);
        ranks("depois do upgrade da rapida de sessao anterior (linha 856)");
    } else if (phase == "s3") {
        // Coverage was measured right after start, before any miss; watch a while for any further build, still without a miss.
        tick_until([] { return false; }, 5.0);
        ranks("depois de 5 s observando, sem miss");
    } else {
        return fail("unknown phase");
    }
    std::printf("marcador: %s\n", marker(cache).c_str());
    cache_report(cache, "no fim");
    std::printf("fim da fase %s\n", phase.c_str());
    std::fflush(stdout);
    std::_Exit(0);   // a build still under way must not hold the test up
}
