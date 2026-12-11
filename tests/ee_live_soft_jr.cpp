// E5e-I: a C switch whose cases only the table of its jr reaches. With the soft checks of a window (C1-C3, LiveRequest::guess_checks_soft)
// each case is a soft group of its own: only the dispatcher checks its words. A rewritten case has to run its new code also when the
// switch's own jr goes to it (that jr used to jump inside its unit straight to the old translation: SW(3) gave 0x13 instead of 0x53).
//   F      addiu v0, zero, 0x25; jr ra                         (a guess: soft)
//   P      calls SW and returns what it returns                (the miss: proven, and SW with it)
//   SW     sltiu, beq to DEF, sll, lui/addiu of the table, addu, lw, jr v0; the cases C0..C3 return 0x10..0x13, DEF 0xFF
// Steps:
//   1. The miss at P translates the window. P(3) 0x13, SW(2) 0x12, SW(7) 0xFF, F 0x25.
//   2. C3's code changes: the window stays in place (P, SW, F, C0 served: the soft groups that did not change are kept), C3 is not,
//      and P(3) (the proven jr) and SW(3) return the new code, 0x53.
//   3. A word of the table changes: SW(1) and P(1) follow it (0xFF); SW(3) stays 0x53.
//   4. C0's code changes after that: P(0) returns 0x50.
// It needs a C++ compiler the live translator can find (clang++ on the PATH).
//
//   ninja -C build/tests ps2eelivesoftjrtest && build/tests/ps2eelivesoftjrtest

#include "../runtime/src/dispatch_cache.hpp"
#include "ps2/ee_live.hpp"
#include "ps2/generated.hpp"
#include "ps2/memory.hpp"
#include "ps2/system.hpp"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <vector>

namespace fs = std::filesystem;

namespace {
constexpr std::uint32_t kProgram = 0x00100000, kProgramSize = 0x1000;
constexpr std::uint32_t kWindow = 0x00400000, kWindowSize = 0x10000;
constexpr std::uint32_t kF = kWindow + 0x100, kP = kWindow + 0x180, kSW = kWindow + 0x200, kC0 = kWindow + 0x240, kDef = kWindow + 0x280;
constexpr std::uint32_t kTab = kWindow + 0x3C0;
constexpr std::uint32_t kData = 0x4C000000;   // opcode 19: no instruction
constexpr std::uint32_t kJrRa = 0x03E00008;

int g_failed = 0;

void check(bool ok, const char *what) {
    if (ok) return;
    std::printf("  FAIL %s\n", what);
    ++g_failed;
}

void put(std::vector<std::uint8_t> &out, std::size_t at, std::uint32_t v) {
    if (out.size() < at + 4) out.resize(at + 4, 0);
    std::memcpy(out.data() + at, &v, 4);
}

void poke(std::uint32_t at, std::uint32_t v) { std::memcpy(ps2::g_ram + at, &v, 4); }

void flush() { ps2::invalidate_window_instances(); }   // what FlushCache does after the game wrote code

std::uint32_t jal(std::uint32_t to) { return 0x0C000000u | ((to >> 2) & 0x03FFFFFFu); }
std::uint32_t beq_v0_zero(std::uint32_t at, std::uint32_t to) { return 0x10400000u | (((to - at - 4) >> 2) & 0xFFFFu); }

void ret(std::uint32_t at, std::uint32_t value) {   // addiu v0, zero, value; jr ra; nop
    poke(at, 0x24020000u | value);
    poke(at + 4, kJrRa);
    poke(at + 8, 0);
}

void load_menu() {
    for (std::uint32_t at = kWindow; at < kWindow + 0x8000; at += 4) poke(at, kData);
    poke(kF - 8, kJrRa);                                      // the end of something before F, so F follows a return
    poke(kF - 4, 0);
    ret(kF, 0x25);
    poke(kP - 8, kJrRa);
    poke(kP - 4, 0);
    poke(kP, 0x03E0402Du);                                    // daddu t0, ra, zero
    poke(kP + 4, jal(kSW));                                   // jal SW
    poke(kP + 8, 0);
    poke(kP + 12, 0x0100F82Du);                               // daddu ra, t0, zero
    poke(kP + 16, kJrRa);
    poke(kP + 20, 0);
    poke(kSW - 8, kJrRa);
    poke(kSW - 4, 0);
    poke(kSW, 0x2C820004u);                                   // sltiu v0, a0, 4
    poke(kSW + 4, beq_v0_zero(kSW + 4, kDef));                // beq v0, zero, DEF
    poke(kSW + 8, 0x00041880u);                               // sll v1, a0, 2
    poke(kSW + 12, 0x3C020000u | (kTab >> 16));               // lui v0, hi(TAB)
    poke(kSW + 16, 0x24420000u | (kTab & 0xFFFFu));           // addiu v0, v0, lo(TAB)
    poke(kSW + 20, 0x00621821u);                              // addu v1, v1, v0
    poke(kSW + 24, 0x8C620000u);                              // lw v0, 0(v1)
    poke(kSW + 28, 0x00400008u);                              // jr v0
    poke(kSW + 32, 0);
    for (std::uint32_t k = 0; k < 4; ++k) {
        ret(kC0 + 16 * k, 0x10 + k);
        poke(kTab + 4 * k, kC0 + 16 * k);
    }
    poke(kDef - 4, 0);
    ret(kDef, 0xFF);
}

// An executable with a code segment (a return at its entry) and the window: an executable segment with nothing in the file.
std::vector<std::uint8_t> program() {
    std::vector<std::uint8_t> e(0x100, 0);
    e[0] = 0x7F; e[1] = 'E'; e[2] = 'L'; e[3] = 'F'; e[4] = 1; e[5] = 1; e[6] = 1;
    const auto h16 = [&](std::size_t at, std::uint16_t v) { std::memcpy(e.data() + at, &v, 2); };
    h16(16, 2); h16(18, 8);
    put(e, 20, 1);
    put(e, 24, kProgram);
    put(e, 28, 52);
    h16(40, 52); h16(42, 32); h16(44, 2);
    const auto segment = [&](std::size_t at, std::uint32_t offset, std::uint32_t address, std::uint32_t file, std::uint32_t memory) {
        put(e, at + 0, 1); put(e, at + 4, offset); put(e, at + 8, address); put(e, at + 12, address);
        put(e, at + 16, file); put(e, at + 20, memory); put(e, at + 24, 5);
    };
    segment(52, 0x100, kProgram, kProgramSize, kProgramSize);
    segment(84, 0, kWindow, 0, kWindowSize);
    std::vector<std::uint8_t> code(kProgramSize, 0);
    put(code, 0, kJrRa);
    e.insert(e.end(), code.begin(), code.end());
    return e;
}

// Runs the game function at pc with a0 to its return; v0.
std::uint32_t run(std::uint32_t pc, std::uint32_t a0 = 0) {
    ps2::Cpu c{};
    c.pc = pc;
    ps2::set32(c.r[31], ps2::kHandlerReturn);
    ps2::set32(c.r[4], a0);
    c.budget = 1000000;
    ps2::dispatch(c, 0, 1);
    if (c.pc != ps2::kHandlerReturn) std::printf("  (the function at 0x%08X ended at 0x%08X)\n", pc, c.pc);
    return c.r[2].w[0];
}
}

int main() {
    const fs::path cache = fs::temp_directory_path() / "ps2-ee-live-soft-jr-test";
    std::error_code error;
    fs::remove_all(cache, error);
#ifdef _WIN32
    _putenv_s("PS2_EE_LIVE_QUICK", "off");
#else
    setenv("PS2_EE_LIVE_QUICK", "off", 1);
#endif
    for (std::uint32_t at = kProgram; at < kProgram + 8; at += 4) poke(at, at == kProgram ? kJrRa : 0);
    load_menu();
    ps2::ee::live::start(program(), cache.string(), "");
    if (!ps2::ee::live::active()) {
        std::printf("ee live soft jr: SKIP, no C++ compiler found for the live translator\n");
        return 77;
    }

    // 1. The miss at P translates the window: P and SW proven, the cases and F soft groups.
    check(ps2::ee::live::translate_missing(kP) && ps2::has_code(kP), "the first miss at P brings it in");
    check(ps2::has_code(kSW) && ps2::has_code(kC0 + 48) && ps2::has_code(kF), "the whole window came in (SW, C3, F)");
    check(run(kP, 3) == 0x13 && run(kSW, 2) == 0x12 && run(kSW, 7) == 0xFF && run(kF) == 0x25, "P(3) 0x13, SW(2) 0x12, SW(7) 0xFF, F 0x25");

    // 2. C3's code changes; SW does not.
    poke(kC0 + 48, 0x24020053u);
    flush();
    check(ps2::has_code(kP) && ps2::has_code(kSW) && ps2::has_code(kF) && ps2::has_code(kC0), "a word only C3's group checks took the window out (P, SW, F, C0)");
    check(!ps2::has_code(kC0 + 48), "C3 is still served after its code changed");
    const std::uint32_t p3 = run(kP, 3), sw3 = run(kSW, 3);
    std::printf("2. C3 changed: P(3) returns 0x%X, SW(3) 0x%X (new code 0x53, old 0x13)\n", p3, sw3);
    check(p3 == 0x53, "P(3) runs C3's old code (the jr of SW went to the old translation)");
    check(sw3 == 0x53, "SW(3) runs C3's old code");
    check(run(kSW, 1) == 0x11 && run(kSW, 0) == 0x10 && run(kF) == 0x25, "SW(1) 0x11, SW(0) 0x10, F 0x25");

    // 3. A word of the table changes: the jr follows the new word (it reads the table when it runs).
    poke(kTab + 4, kDef);
    flush();
    check(run(kSW, 1) == 0xFF && run(kP, 1) == 0xFF && run(kSW, 3) == 0x53 && run(kSW, 2) == 0x12, "SW(1) and P(1) 0xFF, SW(3) 0x53, SW(2) 0x12");

    // 4. C0's code changes too.
    poke(kC0, 0x24020050u);
    flush();
    const std::uint32_t p0 = run(kP, 0);
    std::printf("4. C0 changed: P(0) returns 0x%X (new code 0x50)\n", p0);
    check(p0 == 0x50 && run(kP, 3) == 0x53, "P(0) 0x50, P(3) 0x53");

    std::printf(g_failed ? "ee live soft jr: %d checks FAILED\n" : "ee live soft jr: PASS\n", g_failed);
    std::fflush(stdout);
    std::_Exit(g_failed ? 1 : 0);
}
