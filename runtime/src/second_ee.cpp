// The second main processor (ps2/second_ee.hpp): the interpreter's instructions (interp_ops.inc) on another memory. The headers of the runtime are
// taken in under another name, so that everything inline in them reaches this file's memory and nothing of the game's.
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <vector>
#include <array>
#include <atomic>
#include <cstdint>
#include <initializer_list>
#include <span>
#include <string>
#include <type_traits>
#include <utility>
#define PS2_LIVE_EE
#define ps2 ps2_second
#include "ps2/generated.hpp"
#include "../../recomp/r5900.hpp"
namespace ps2 {
std::uint8_t *g_live_ram = nullptr, *g_live_spr = nullptr;
static const std::uint64_t g_no_epoch = 0;
const std::uint64_t *g_live_soft_epoch = &g_no_epoch;
bool g_watch_on = false;
std::uint32_t g_watch_base = 0, g_watch_end = 0;
static bool g_stopped = false;
static bool g_turn_trace = false;
static int g_strange = 0;
static std::uint32_t folded(std::uint32_t a) { return a & 0x1FFFFFFF; }  // the uncached and the kernel's views of the memory
template <typename T> static T odd(std::uint32_t a) {
    if (folded(a) <= kRamSize - sizeof(T)) return load<T>(g_live_ram + folded(a));
    if (++g_strange <= 20) std::fprintf(stderr, "[second] read of %08X\n", a);
    return {};
}
template <typename T> static void odd(std::uint32_t a, const T &v) {
    if (folded(a) <= kRamSize - sizeof(T)) return store(g_live_ram + folded(a), v);
    if (++g_strange <= 20) std::fprintf(stderr, "[second] write to %08X\n", a);
}
std::uint8_t slow_ld8(std::uint32_t a) { return odd<std::uint8_t>(a); }
std::uint16_t slow_ld16(std::uint32_t a) { return odd<std::uint16_t>(a); }
std::uint32_t slow_ld32(std::uint32_t a) { return odd<std::uint32_t>(a); }
std::uint64_t slow_ld64(std::uint32_t a) { return odd<std::uint64_t>(a); }
void slow_ld128(std::uint32_t a, Reg128 &out) { out = odd<Reg128>(a); }
void slow_st8(std::uint32_t a, std::uint8_t v) { odd(a, v); }
void slow_st16(std::uint32_t a, std::uint16_t v) { odd(a, v); }
void slow_st32(std::uint32_t a, std::uint32_t v) { odd(a, v); }
void slow_st64(std::uint32_t a, std::uint64_t v) { odd(a, v); }
void slow_st128(std::uint32_t a, const Reg128 &v) { odd(a, v); }
void watch_hit(std::uint32_t, std::uint32_t, const char *) {}
void watch_span(std::uint32_t, std::uint32_t, const char *) {}
void stop(Cpu &, std::uint32_t pc, const char *what) { g_stopped = true, std::fprintf(stderr, "[second] %s at %08X\n", what, pc); }
void breakpoint(Cpu &c, std::uint32_t pc) { stop(c, pc, "break"); }
void trap(Cpu &c, std::uint32_t pc) { stop(c, pc, "trap"); }
std::uint32_t mfc0(Cpu &, std::uint32_t, std::uint32_t) { return 0; }
void mtc0(Cpu &, std::uint32_t, std::uint32_t) {}
void set_interrupts(Cpu &, bool) {}
bool cpcond0(Cpu &) { return true; }
std::uint32_t mfperf(Cpu &, std::uint32_t) { return 0; }
void mtperf(Cpu &, std::uint32_t, std::uint32_t) {}
std::uint32_t cfc1(Cpu &c, std::uint32_t reg) { return reg == 31 ? c.fcr31 : 0x2E00; }
void ctc1(Cpu &c, std::uint32_t reg, std::uint32_t value) { if (reg == 31) c.fcr31 = value; }
std::uint32_t cfc2(Cpu &c, std::uint32_t reg) { return reg < 16 ? c.vu0.vi[reg] : 0; }
void ctc2(Cpu &c, std::uint32_t reg, std::uint32_t value) { if (reg && reg < 16) c.vu0.vi[reg] = static_cast<std::uint16_t>(value); }
void vcallms(Cpu &c, std::uint32_t address) { stop(c, address, "a vector program"); }
bool vu0_busy(Cpu &) { return false; }
void vu0_wait(Cpu &) {}
static std::uint8_t g_vu0[4096];
std::uint8_t *vu0_data() { return g_vu0; }

namespace {
using recomp::Flow;
using recomp::Insn;
using enum recomp::Op;
#include "interp_ops.inc"

struct Known { std::uint32_t word = 0; recomp::Op op = Sll; Flow flow = Flow::None; };
Known g_known[4096];
Insn fetch(std::uint32_t pc, Flow &flow) {
    const auto word = ld32(pc);
    auto &e = g_known[word * 0x9E3779B1u >> 20];
    if (e.word != word) { const Insn i = recomp::decode(word, 0); e = {word, i.op, recomp::flow(i.op)}; }
    flow = e.flow;
    return {pc, word, e.op};
}
Cpu g_cpu;
constexpr std::uint32_t kHome = 0x000FFFF0;  // where a call of ours returns to
}  // namespace

bool run(Cpu &c, std::uint32_t pc, std::uint32_t most, std::uint32_t &steps) {
    g_stopped = false;
    for (steps = 0; pc != kHome; ++steps) {
        if (steps >= most || g_stopped) { c.pc = pc; return false; }
        Flow flow, none;
        const Insn i = fetch(pc, flow);
        if (i.op == Syscall) { set32(c.r[2], 0); pc += 4; continue; }
        if (!recomp::has_delay_slot(i.op)) {
            if (!simple(c, i)) { c.pc = pc; return false; }
            pc += 4;
            continue;
        }
        std::uint32_t to = pc + 8;
        bool slot = true;
        switch (i.op) {
        case J: to = i.branch_target_of(); break;
        case Jal: link(c, 31, pc + 8), to = i.branch_target_of(); break;
        case Jr: to = w(c, i.rs()); break;
        case Jalr: to = w(c, i.rs()), link(c, i.rd(), pc + 8); break;
        default: {
            const bool go = condition(c, i);
            if (i.op == Bltzal || i.op == Bgezal || i.op == Bltzall || i.op == Bgezall) link(c, 31, pc + 8);
            if (go) to = i.branch_target_of();
            else slot = flow != Flow::BranchLikely && i.op != Bltzall && i.op != Bgezall;
        }
        }
        if (slot) {
            const Insn s = fetch(pc + 4, none);
            if (recomp::has_delay_slot(s.op) || s.op == Syscall || !simple(c, s)) { stop(c, pc + 4, "a delay slot"); c.pc = pc; return false; }
        }
        pc = to;
    }
    return true;
}
Cpu &cpu() { return g_cpu; }
}  // namespace ps2
#undef ps2

#include "ps2/second_ee.hpp"

namespace ps2::second {
std::uint8_t *memory() {
    static const auto ram = std::make_unique<std::uint8_t[]>(ps2_second::kRamSize + ps2_second::kScratchpadSize + 64);
    if (!ps2_second::g_live_ram) {
        const auto at = reinterpret_cast<std::uint8_t *>((reinterpret_cast<std::uintptr_t>(ram.get()) + 63) & ~std::uintptr_t{63});
        ps2_second::g_live_ram = at, ps2_second::g_live_spr = at + ps2_second::kRamSize;
    }
    return ps2_second::g_live_ram;
}
void start(std::uint32_t gp, std::uint32_t stack) {
    auto &c = ps2_second::cpu();
    c = {};
    c.r[28].sd[0] = static_cast<std::int32_t>(gp), c.r[29].sd[0] = static_cast<std::int32_t>(stack);
    c.vu0.vf[0].w[3] = 0x3F800000;
}
Result call(std::uint32_t function, std::span<const std::uint32_t> arguments, std::span<const float> floats, std::uint32_t most) {
    auto &c = ps2_second::cpu();
    memory();
    const auto stack = c.r[29];
    for (std::size_t i = 0; i < arguments.size() && i < 8; ++i) c.r[4 + i].sd[0] = static_cast<std::int32_t>(arguments[i]);
    for (std::size_t i = 0; i < floats.size() && i < 8; ++i) c.f[12 + i] = std::bit_cast<std::uint32_t>(floats[i]);
    c.r[31].sd[0] = 0x000FFFF0;
    Result r;
    r.done = ps2_second::run(c, function, most, r.steps);
    c.r[29] = stack;
    r.v0 = c.r[2].w[0], r.f0 = std::bit_cast<float>(c.f[0]), r.at = c.pc;
    if (!r.done) std::fprintf(stderr, "[second] %08X did not end: %u steps, at %08X\n", function, r.steps, r.at);
    return r;
}
}  // namespace ps2::second
