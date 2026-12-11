// E5f (F3): an entry that the generator adds after the soft checks were made (recomp/codegen.cpp, add_required_entries) inside the
// body of a soft group (C1-C3, LiveRequest::guess_checks_soft) has a group of its own: the dispatcher reaching it directly (a jr, a
// jalr, a thread that resumes there) checks the words first and does not run the old code after they changed.
// Every function but P follows a return, so only a guess finds it (a soft group); the window has 16 KiB units.
//   P   0x400180  addiu v0, 0x11; jr ra                                    (the miss: proven)
//   G4  0x400800  b R with a syscall in its slot (a complex slot), R 0x400820: addiu v0, 0x33; jr ra    (R: a resume of the slot)
//   G   0x403FF0  4 x addiu v1, v1, 1, X 0x404000: addiu v0, 0x30; jr ra    (X: the unit boundary)
//   G2  0x404100  addiu v1, v1, 1; j Y, Y 0x408010: addiu v0, 0x31; jr ra  (Y: a target in another unit)
//   G3  0x40BFF0  3 x addiu v1, v1, 1; beq v1, zero, G3 (its slot on the boundary), Z 0x40C004: addiu v0, 0x32; jr ra   (Z: a+8 across
//                 the boundary; after a jal the place it returns to is an entry of the analysis already, with a group of its own)
// Steps:
//   1. The miss at P translates the window: X, Y, Z and R are served and return 0x30..0x33.
//   2. A flush with nothing changed keeps them served (no group made too wide).
//   3. The first word of X, Y, Z and R changes (0x70..0x73) and the dispatcher goes to each directly: the new code.
//   4. G runs (its own group sees the change), then X again: still the new code.
// It needs a C++ compiler the live translator can find (clang++ on the PATH).
//
//   ninja -C build/tests ps2eelivesoftaddedtest && build/tests/ps2eelivesoftaddedtest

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
constexpr std::uint32_t kP = kWindow + 0x180;
constexpr std::uint32_t kG4 = kWindow + 0x800, kR = kWindow + 0x820;
constexpr std::uint32_t kG = kWindow + 0x3FF0, kX = kWindow + 0x4000;
constexpr std::uint32_t kG2 = kWindow + 0x4100, kY = kWindow + 0x8010;
constexpr std::uint32_t kG3 = kWindow + 0xBFF0, kZ = kWindow + 0xC004;
constexpr std::uint32_t kData = 0x4C000000;   // opcode 19: no instruction
constexpr std::uint32_t kJrRa = 0x03E00008, kAddiuV1 = 0x24630001u;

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

std::uint32_t j(std::uint32_t to) { return 0x08000000u | ((to >> 2) & 0x03FFFFFFu); }
std::uint32_t b(std::uint32_t at, std::uint32_t to) { return 0x10000000u | (((to - at - 4) >> 2) & 0xFFFFu); }   // beq zero, zero

void ret(std::uint32_t at, std::uint32_t value) {   // addiu v0, zero, value; jr ra; nop
    poke(at, 0x24020000u | value);
    poke(at + 4, kJrRa);
    poke(at + 8, 0);
}

void after_return(std::uint32_t at) {   // the end of something before at, so that a guess takes at for a function
    poke(at - 8, kJrRa);
    poke(at - 4, 0);
}

void load() {
    for (std::uint32_t at = kWindow; at < kWindow + kWindowSize; at += 4) poke(at, kData);
    after_return(kP);
    ret(kP, 0x11);
    after_return(kG4);
    poke(kG4, b(kG4, kR));
    poke(kG4 + 4, 0x0000000Cu);   // syscall in the slot of the branch
    for (std::uint32_t at = kG4 + 8; at < kR; at += 4) poke(at, kAddiuV1);
    ret(kR, 0x33);
    after_return(kG);
    for (std::uint32_t at = kG; at < kX; at += 4) poke(at, kAddiuV1);   // a nop would be taken for padding
    ret(kX, 0x30);
    after_return(kG2);
    poke(kG2, kAddiuV1);
    poke(kG2 + 4, j(kY));
    poke(kG2 + 8, 0);
    ret(kY, 0x31);
    after_return(kG3);
    for (std::uint32_t at = kG3; at < kG3 + 12; at += 4) poke(at, kAddiuV1);
    poke(kG3 + 12, 0x10600000u | (((kG3 - (kG3 + 12) - 4) >> 2) & 0xFFFFu));   // 0x40BFFC beq v1, zero, G3: slot 0x40C000, then Z
    poke(kG3 + 16, 0);
    ret(kZ, 0x32);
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

// Runs the game code at pc to its return, coming in through the dispatcher; v0.
std::uint32_t run(std::uint32_t pc) {
    ps2::Cpu c{};
    c.pc = pc;
    ps2::set32(c.r[31], ps2::kHandlerReturn);
    c.budget = 1000000;
    ps2::dispatch(c, 0, 1);
    if (c.pc != ps2::kHandlerReturn) std::printf("  (the code at 0x%08X ended at 0x%08X)\n", pc, c.pc);
    return c.r[2].w[0];
}

struct Case {
    const char *name;
    std::uint32_t at, old_value, new_value;
};
const Case kCases[] = {{"X, unit boundary", kX, 0x30, 0x70}, {"Y, target in another unit", kY, 0x31, 0x71},
                       {"Z, a+8 across a boundary", kZ, 0x32, 0x72}, {"R, resume of a complex slot", kR, 0x33, 0x73}};
}

int main() {
    const fs::path cache = fs::temp_directory_path() / "ps2-ee-live-soft-added-test";
    std::error_code error;
    fs::remove_all(cache, error);
#ifdef _WIN32
    _putenv_s("PS2_EE_LIVE_QUICK", "off");
#else
    setenv("PS2_EE_LIVE_QUICK", "off", 1);
#endif
    for (std::uint32_t at = kProgram; at < kProgram + 8; at += 4) poke(at, at == kProgram ? kJrRa : 0);
    load();
    ps2::ee::live::start(program(), cache.string(), "");
    if (!ps2::ee::live::active()) {
        std::printf("ee live soft added: SKIP, no C++ compiler found for the live translator\n");
        return 77;
    }

    // 1. One translation of the whole window.
    check(ps2::ee::live::translate_missing(kP) && ps2::has_code(kP), "the first miss at P brings it in");
    for (const Case &k : kCases) {
        const bool served = ps2::has_code(k.at);
        const std::uint32_t v = run(k.at);
        std::printf("1. %-28s served %d, returns 0x%X (0x%X)\n", k.name, served, v, k.old_value);
        check(served && v == k.old_value, k.name);
    }

    // 2. Nothing changed: all still served.
    flush();
    for (const Case &k : kCases) check(ps2::has_code(k.at) && run(k.at) == k.old_value, "a flush without a change keeps the entry served");

    // 3. The first word of each changes; the dispatcher goes there directly.
    for (const Case &k : kCases) poke(k.at, 0x24020000u | k.new_value);
    flush();
    check(ps2::has_code(kP), "P (hard words unchanged) is still served");
    for (const Case &k : kCases) {
        const std::uint32_t v = run(k.at);
        std::printf("3. %-28s returns 0x%X (new 0x%X, old 0x%X)\n", k.name, v, k.new_value, k.old_value);
        check(v == k.new_value, k.name);
    }

    // 4. G is translated again, then X once more.
    const std::uint32_t g = run(kG), x = run(kX);
    std::printf("4. G returns 0x%X, then X 0x%X (new 0x70)\n", g, x);
    check(g == 0x70 && x == 0x70, "G and X after G's new translation");

    std::printf(g_failed ? "ee live soft added: %d checks FAILED\n" : "ee live soft added: PASS\n", g_failed);
    std::fflush(stdout);
    std::_Exit(g_failed ? 1 : 0);
}
