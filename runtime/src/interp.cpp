#include "interp.hpp"
#include "dispatch_cache.hpp"
#include "ee_tier1.hpp"

#include "ps2/ee_live.hpp"
#include "ps2/generated.hpp"
#include "ps2/os.hpp"
#include "ps2/system.hpp"

#include "r5900.hpp"

#include <algorithm>
#include <bit>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <unordered_map>

// The main processor interpreter.
//
// A game reaches code the build has no translation for (another stage, another path through the menus): the translated program stops
// there, or the game waits while the code is translated and compiled (ee_live.cpp). This runs that code instead, one instruction at a
// time, and hands control back to translated code at the first place that has some.
//
// It does what recomp/codegen.cpp writes for the same instructions, and charges cycles the way the translated code does, so that a game
// goes the same way (the same state, the same emulated time) whichever of the two ran a piece of code:
//   - a plain instruction costs 1, a branch with its delay slot costs 2, whether the branch is taken or not;
//   - translated code adds the plain instructions up and charges them in blocks: at the next branch (together with the branch's 2), before
//     a syscall, before COP0 register 25 (the performance counters), at the entry of a block that a branch can reach (a label) and at
//     the end of a 16 KiB unit. Hardware that is read or written in the middle of a block (a timer, a DMA channel) sees the time of the
//     last charge, not the exact instruction. So that the interpreter shows hardware the same time, it keeps the same count and charges at
//     the same places: a label is a target of a branch or jump that the scan of the 16 KiB around it finds (labels_for);
//   - the preemption point of a backward branch (budget below zero: preempt()) is the same.
// The first port of this was upstream's pull request 33 (commit 686d9aa, "An EE interpreter for code the translation lacks", MIT), which
// follows codegen.cpp the same way; this one follows our codegen.cpp (floating point flags, the performance counters, branches in delay
// slots, the cycle count).
namespace ps2 {

bool g_turn_trace = false;

namespace {

using recomp::Flow;
using recomp::Insn;
using enum recomp::Op;

#include "interp_ops.inc"

// A tier 1 call can only reach an operation on registers. No syscall, interrupt,
// interlock or hardware access can re-enter the guest while a page is executing.
template <recomp::Op op> constexpr ee::tier1::Helper register_op() {
    if constexpr ((op >= Mult && op <= Divu) || (op >= Madd && op <= Pexcw) ||
                  (op >= AddS && op <= CvtSW) || (op >= Vaddbc && op <= Vior) ||
                  (op >= Vaddabc && op <= Vmr32) || (op >= Vdiv && op <= Vmfir) ||
                  (op >= Vrnext && op <= Vrxor) || op == Mfsa || op == Mtsa || op == Mtsab || op == Mtsah)
        return [](Cpu &c, std::uint32_t word) { simple_exec<op>(c, Insn{0, word, op}); };
    return nullptr;
}

}  // namespace

ee::tier1::Helper ee::tier1::register_helper(recomp::Op op) {
    if constexpr (ee::tier1::supported) {
#define HELPER(name) register_op<recomp::Op::name>(),
        static constexpr Helper table[] = {R5900_OPS(HELPER)};
#undef HELPER
        return table[static_cast<unsigned>(op)];
    }
    return nullptr;
}

namespace {

// ---------------------------------------------------------------------------------------------------------------- decoding

// decode() and flow() are two calls into another file; the same words come again and again, so the answer is kept by the word.
struct Decoded {
    std::uint32_t word = 0;
    recomp::Op op = recomp::Op::Sll;   // what 0 (a nop) decodes to: an empty slot is right for every word that hashes elsewhere
    Flow flow = Flow::None;
};
Decoded g_decoded[4096];

inline const Decoded &decoded(std::uint32_t word) {
    Decoded &e = g_decoded[(word * 0x9E3779B1u) >> 20];
    if (e.word != word) [[unlikely]] {
        const Insn i = recomp::decode(word, 0);
        e = Decoded{word, i.op, recomp::flow(i.op)};
    }
    return e;
}

inline Insn fetch(std::uint32_t pc) {
    const std::uint32_t word = ld32(pc);
    return Insn{pc, word, decoded(word).op};
}

// ---------------------------------------------------------------------------------------------------------------- labels

// Where translated code charges the plain instructions it has added up (the top of this file): at the blocks' starts. A label of the
// translation is a target of a branch or jump (inside its unit, or an entry of the unit when it is in another one), a function entry and
// the start of a 16 KiB unit. The interpreter finds the targets by looking through the 16 KiB around the code it runs, and a bit more on
// both sides (a branch reaches 128 KiB; functions do not branch that far), once per frame and 16 KiB of code and again when the game has
// flushed its instruction cache (an overlay loaded and called within one frame). It is exact for code the
// scan sees as the translator saw it; a data word that looks like a branch makes one label too many, which costs nothing but the position
// of a charge inside a block.
constexpr std::uint32_t kRegionBytes = 0x4000, kRegionWords = kRegionBytes / 4, kScanMargin = 0x8000;

struct Labels {
    std::uint64_t generation = 0;
    std::uint32_t base = 0;
    std::uint64_t hash = 0;
    std::uint64_t frame = ~0ull, epoch = 0;   // when the hash was last looked at; the epoch is the one of dispatch_cache.hpp
    std::uint64_t bits[kRegionWords / 64] = {};
    bool is(std::uint32_t pc) const {
        const std::uint32_t o = (pc - base) >> 2;
        return (bits[o >> 6] >> (o & 63u)) & 1u;
    }
};
std::unordered_map<std::uint32_t, Labels> g_labels;   // by 16 KiB region; nodes stay where they are

// The scan reads the memory itself, not through ld32(): a word of hardware must not be read for looking at it.
inline std::uint32_t ram_word(std::uint32_t a) {
    std::uint32_t v;
    std::memcpy(&v, g_ram + a, 4);
    return v;
}

std::uint64_t region_hash(std::uint32_t base) {
    std::uint64_t h = 0xCBF29CE484222325ull;
    for (std::uint32_t o = 0; o < kRegionBytes; o += 8) {
        std::uint64_t word;
        std::memcpy(&word, g_ram + base + o, 8);
        h = (h ^ word) * 0x100000001B3ull;
        h ^= h >> 29;
    }
    return h;
}

void scan_labels(Labels &l) {
    std::uint64_t before[kRegionWords / 64];
    std::memcpy(before, l.bits, sizeof before);
    for (auto &b : l.bits) b = 0;
    l.bits[0] = 1;   // the start of the unit: translated code charges before it runs on into the next unit
    const std::uint32_t from = l.base >= kScanMargin ? l.base - kScanMargin : 0u, to = std::min(l.base + kRegionBytes + kScanMargin, kRamSize);
    for (std::uint32_t a = from; a < to; a += 4) {
        const std::uint32_t word = ram_word(a);
        const std::uint32_t top = word >> 26;
        // Only jumps and branches can be targets: keep the other words out of decode() (most of the words)
        if (top != 0 && top != 1 && top != 2 && top != 3 && !(top >= 4 && top <= 7) && !(top >= 20 && top <= 23) && top != 16 && top != 17 && top != 18) continue;
        const Insn i = recomp::decode(word, a);
        switch (recomp::flow(i.op)) {
        case Flow::Branch: case Flow::BranchLikely: case Flow::Jump: case Flow::Call: break;
        default: continue;
        }
        const std::uint32_t t = i.branch_target_of();
        if (t - l.base < kRegionBytes) {
            const std::uint32_t o = (t - l.base) >> 2;
            l.bits[o >> 6] |= 1ull << (o & 63u);
        }
    }
    // A tier 1 block depends on the labels and on its own words, which it compares itself. Data beside the code changes in every frame
    // in some games (Metal Gear Solid 3, Silent Hill 2): the labels stay the same then, and so do the blocks.
    if (std::memcmp(before, l.bits, sizeof before)) ++l.generation;
}

const std::uint64_t *const g_epoch = soft_epoch_ptr();

const Labels *labels_for(std::uint32_t pc) {
    const std::uint32_t base = pc & ~(kRegionBytes - 1u);
    static Labels outside;   // code that is not in main memory (the scratchpad): the start of the region is all there is
    if (base >= kRamSize) {
        outside.base = base;
        outside.epoch = *g_epoch;
        outside.bits[0] = 1;
        return &outside;
    }
    Labels &l = g_labels[base >> 14];
    const std::uint64_t frame = frame_count();
    if (l.frame == frame && l.epoch == *g_epoch) return &l;
    const std::uint64_t hash = region_hash(base);
    if (l.frame == ~0ull || l.hash != hash || l.base != base) {
        l.base = base;
        l.hash = hash;
        scan_labels(l);
    }
    l.frame = frame;
    l.epoch = *g_epoch;
    return &l;
}

// ---------------------------------------------------------------------------------------------------------------- accounting

std::uint64_t g_charged = 0;   // cycles charged by the shared execution loop
std::uint64_t g_entries = 0;   // times dispatch() started it

void report() {
    if (const auto t = ee::tier1::stats(); t.blocks && !os::env("PS2_EE_TIER1_STATS").empty())
        std::fprintf(stderr, "[ee-tier1] %llu blocks, %llu bytes, %llu runs, %llu instructions, %llu invalidations\n",
                     static_cast<unsigned long long>(t.blocks), static_cast<unsigned long long>(t.bytes),
                     static_cast<unsigned long long>(t.runs), static_cast<unsigned long long>(t.instructions),
                     static_cast<unsigned long long>(t.invalidations));
    if (g_entries && !os::env("PS2_INTERP_STATS").empty())
        std::fprintf(stderr, "[interp] %llu cycles in %llu entries (including tier 1)\n", static_cast<unsigned long long>(g_charged), static_cast<unsigned long long>(g_entries));
}
[[maybe_unused]] const bool g_report_registered = (os::at_exit(report), true);

}  // namespace

std::uint64_t interp_instructions() { return g_charged; }

namespace {

inline void charge(Cpu &c, std::uint32_t n) {
    c.budget -= static_cast<std::int32_t>(n);
    g_charged += n;
}

// ---------------------------------------------------------------------------------------------------------------- control flow

enum class Go { Continue, Return, Dispatch };

// A branch or jump with its delay slot has run, and the code goes on at `pc`. A backward one is where translated code may be preempted.
inline Go jump(Cpu &c, std::uint32_t target, std::uint32_t from, std::uint32_t &pc) {
    if (target <= from && c.budget < 0 && preempt_at(c, target)) {
        c.pc = target | kUnwind;
        return Go::Return;
    }
    pc = target;
    return Go::Continue;
}

// What the flow of control does once the instruction in hand has run (codegen.cpp, Next).
struct Next {
    enum Kind { Jump, Call, Return, Indirect, IndirectCall };
    Kind kind;
    std::uint32_t pc;    // Jump, Call: the target
    std::uint32_t ret;   // Call, IndirectCall: where the callee returns to
    std::uint32_t var;   // Return, Indirect, IndirectCall: the target
    bool known() const { return kind == Jump || kind == Call; }
};

constexpr unsigned kMaxNesting = 8;   // codegen.cpp: the same limit on branches in delay slots

// A call to a known target: translated code calls inside its own image without setting c.pc (interp.hpp, call_quiet)
inline void call_direct(Cpu &c, std::uint32_t target, std::uint32_t from, std::uint32_t depth) {
    if (same_image(from, target)) call_quiet(c, target, depth);
    else call(c, target, depth);
}

Go transfer(Cpu &c, const Next &n, std::uint32_t from, std::uint32_t depth, std::uint32_t &pc) {
    switch (n.kind) {
    case Next::Jump:
        return jump(c, n.pc, from, pc);
    case Next::Call:
        call_direct(c, n.pc, from, depth + 1u);
        if (c.pc != n.ret) return Go::Return;
        return jump(c, n.ret, from, pc);
    case Next::Return:
        c.pc = n.var;
        return Go::Return;
    case Next::Indirect:
        c.pc = n.var;
        return Go::Dispatch;
    case Next::IndirectCall:
        c.pc = n.var;
        call(c, n.var, depth + 1u);
        if (c.pc != n.ret) return Go::Return;
        return jump(c, n.ret, from, pc);
    }
    return Go::Return;
}

// Runs the instruction at p as the delay slot of the pending transfer `next`, then makes the transfer. A branch there does what
// ps2autotests recorded on a console (codegen.cpp, slot_flow): the first branch has already sent the fetch to its target, so the
// instruction at that target becomes the delay slot of the second branch, which then goes to its own target. A branch-likely that is not
// taken drops that instruction instead. BC1T and BC1F are the exception in the recording: the result is that of the last branch of the
// chain, as if each one replaced the earlier target and took the instruction after it in memory as its delay slot. A syscall in a delay
// slot resumes at the destination of the branch.
Go slot_flow(Cpu &c, std::uint32_t p, const Next &next, unsigned nesting, std::uint32_t depth, std::uint32_t &pc) {
    const Insn x = fetch(p);
    if (x.op == Invalid || nesting > kMaxNesting) {
        stop(c, p, "unsupported delay slot");
        return Go::Return;
    }
    if (!recomp::has_delay_slot(x.op)) {
        if (x.op != Syscall) {
            if (!simple(c, x)) return Go::Return;
        } else {
            const std::uint32_t where = next.known() ? next.pc : next.var;
            c.pc = where;
            syscall(c, p);
            if (c.pc != where) return Go::Return;
        }
        return transfer(c, next, p, depth, pc);
    }

    const std::uint32_t ret = p + 8, target = x.branch_target_of();
    const bool likely = recomp::flow(x.op) == Flow::BranchLikely || x.op == Bltzall || x.op == Bgezall;
    bool has_condition = true, go = true;
    Next to{Next::Jump, target, 0, 0};
    switch (x.op) {
    case J:
        has_condition = false;
        break;
    case Jal:
        has_condition = false;
        link(c, 31, ret);
        to = Next{Next::Call, target, ret, 0};
        break;
    case Jr: {
        has_condition = false;
        const std::uint32_t dst = w(c, x.rs());
        to = Next{x.rs() == 31 ? Next::Return : Next::Indirect, 0, 0, dst};
        break;
    }
    case Jalr: {
        has_condition = false;
        const std::uint32_t dst = w(c, x.rs());
        link(c, x.rd(), ret);
        to = Next{Next::IndirectCall, 0, ret, dst};
        break;
    }
    case Bltzal: case Bgezal: case Bltzall: case Bgezall:
        go = condition(c, x);
        link(c, 31, ret);
        to = Next{Next::Call, target, ret, 0};
        break;
    default:
        go = condition(c, x);
        break;
    }
    if (!has_condition || go) {
        if (x.op == Bc1f || x.op == Bc1t) return slot_flow(c, p + 4, to, nesting + 1, depth, pc);
        // When the pending transfer is a jump through a register (jr, jalr), its target is only known now; the instruction there is the
        // slot all the same (WRC 4: blez, blez in its slot, both to a jr ra).
        return slot_flow(c, next.known() ? next.pc : next.var, to, nesting + 1, depth, pc);
    }
    if (!likely) return transfer(c, next, p, depth, pc);
    Next skipped = next;
    if (next.known()) skipped.pc += 4;
    else skipped.var += 4;
    return transfer(c, skipped, p, depth, pc);
}

}  // namespace

// The delay slot of a chain of branches in delay slots that lies where a register points (codegen.cpp, runtime_slot): the translated code
// cannot know the instruction, so it asks the dispatcher (dispatch.cpp) to run the one at c.pc here, and makes the transfer to `to` itself
// when c.pc is `to` afterwards. A syscall there resumes at `to`, as in slot_flow; a branch there (a third level of the chain at an address
// only known at run time) is not done, as before this existed.
void delay_slot_at(Cpu &c, std::uint32_t to) {
    const std::uint32_t p = c.pc;
    const Insn x = fetch(p);
    if (x.op == Invalid || recomp::has_delay_slot(x.op)) {
        stop(c, p, "unsupported delay slot");
        return;
    }
    if (x.op == Syscall) {
        c.pc = to;
        syscall(c, p);
        return;
    }
    if (!simple(c, x)) return;
    c.pc = to;
}

namespace {

// The delay slot of a branch whose slot is not a branch or a syscall: one plain instruction.
inline bool slot(Cpu &c, const Insn &ds) {
    if (ds.op == Invalid) {
        stop(c, ds.pc, "unsupported delay slot");
        return false;
    }
    return simple(c, ds);
}

bool g_verbose = false, g_verbose_known = false;
std::uint32_t g_reported = 0;

}  // namespace

// ---------------------------------------------------------------------------------------------------------------- the interpreter

void interpret(Cpu &c, std::uint32_t, std::uint32_t depth) { [[clang::musttail]] return interpret_from(c, c.pc, depth); }

void interpret_from(Cpu &c, std::uint32_t start, std::uint32_t depth) {
    // A translated block interrupted by a code change passes its uncharged instruction count in place of an aligned PC.
    std::uint32_t pending = (start & 1u) ? start >> 2 : 0u;
    std::uint32_t pc = (start & 1u) ? c.pc : start;
    ++g_entries;
    if (!g_verbose_known) {
        g_verbose_known = true;
        g_verbose = !os::env("PS2_INTERP_VERBOSE").empty();
    }
    if (g_verbose && g_reported < 200) {
        ++g_reported;
        std::fprintf(stderr, "[interp] interpreting at 0x%08X (ra 0x%08X, frame %llu)\n", pc, c.r[31].w[0], static_cast<unsigned long long>(frame_count()));
    }
    if (!pending && ee::live::nothing_at(pc)) [[unlikely]] return missing_code(c, pc);
    const bool forced_any = interp_forced_any();
    const bool native = ee::tier1::supported && ee::tier1::enabled();
    const Labels *labels = labels_for(pc);
    std::uint32_t seen_epoch = modules_epoch();
    bool resumed = pending != 0;
    bool check = false;          // at the start of a block that a branch reached: look for translated code
    std::uint32_t from = pc;     // the branch that reached it

    for (;;) {
        // back to translated code at the first branch target that has some. Only when something could have changed since the last look
        // (a module was added): a look into the modules costs about as much as a hundred instructions.
        if (check) {
            bool look = false;
            if (forced_any || resumed) { look = true; resumed = false; }
            else if (const std::uint32_t epoch = modules_epoch(); epoch != seen_epoch) {
                seen_epoch = epoch;
                look = true;
            }
            if (look && code_translated(pc)) {
                if (same_image(from, pc)) [[clang::musttail]] return call_quiet(c, pc, depth);
                c.pc = pc;
                [[clang::musttail]] return dispatch(c, 0u, depth);
            }
            check = false;
        }
        for (;;) {
            if (pc - labels->base >= kRegionBytes || labels->epoch != *g_epoch) [[unlikely]] labels = labels_for(pc);
            if (pending && labels->is(pc)) {
                charge(c, pending);
                pending = 0;
            }
            ee::tier1::Result block;
            if (native && !g_turn_trace && !(forced_any && interp_forced(pc))) {
                block = ee::tier1::run(c, pc, labels->bits, labels->generation);
                pending += block.plain;
                pc += 4 * block.plain;
                if (!block.slow && block.branch.op == Invalid) continue;
            }
            const bool compiled = block.branch.op != Invalid;
            const Insn i = compiled ? block.branch : fetch(pc);
            const Flow fl = compiled ? Flow::Branch : decoded(i.word).flow;
            if (fl == Flow::None) [[likely]] {
                if (i.op == Syscall) {
                    if (g_turn_trace && turn_line()) std::fprintf(stderr, "[loop]     pc %08X syscall %u\n", pc, c.r[3].w[0]);
                    charge(c, pending);
                    pending = 0;
                    const std::uint32_t next = pc + 4u;
                    c.pc = next;
                    syscall(c, pc);
                    if (c.pc != next) return;
                } else {
                    if (i.op == Mfc0 || i.op == Mtc0) {
                        if (i.rd() == 25) {
                            charge(c, pending);
                            pending = 0;
                        }
                    }
                    if (!simple(c, i)) return;
                }
                ++pending;
                pc += 4u;
                continue;
            }
            if (i.op == Eret) {
                charge(c, pending);
                c.pc = eret(c);
                [[clang::musttail]] return dispatch(c, 0u, depth);
            }
            if (fl == Flow::Stop) {
                charge(c, pending);
                stop(c, pc, recomp::name(i.op));
                return;
            }
            // A branch or jump: it and its delay slot cost 2, with the plain instructions before them
            charge(c, pending + 2u);
            pending = 0;
            from = pc;
            const Insn ds = fetch(pc + 4u);
            if (ds.op != Invalid && (recomp::has_delay_slot(ds.op) || ds.op == Syscall)) {
                switch (slot_flow(c, pc, Next{Next::Jump, pc + 4u, 0, 0}, 0, depth, pc)) {
                case Go::Continue: check = true; break;
                case Go::Return: return;
                case Go::Dispatch: [[clang::musttail]] return dispatch(c, 0u, depth);
                }
                break;
            }
            const std::uint32_t ret = pc + 8u, t = i.branch_target_of();
            switch (i.op) {
            case Jal:
                link(c, 31, ret);
                if (!slot(c, ds)) return;
                call_direct(c, t, i.pc, depth + 1u);
                if (c.pc != ret) return;
                pc = ret;
                continue;
            case Bltzal: case Bgezal: {
                const bool go = (compiled ? block.value != 0 : condition(c, i));
                link(c, 31, ret);
                if (!slot(c, ds)) return;
                if (go) {
                    call_direct(c, t, i.pc, depth + 1u);
                    if (c.pc != ret) return;
                }
                pc = ret;
                continue;
            }
            case Bltzall: case Bgezall: {
                const bool go = (compiled ? block.value != 0 : condition(c, i));
                link(c, 31, ret);
                if (go) {
                    if (!slot(c, ds)) return;
                    call_direct(c, t, i.pc, depth + 1u);
                    if (c.pc != ret) return;
                }
                pc = ret;
                continue;
            }
            case Jalr: {
                const std::uint32_t target = compiled ? block.value : w(c, i.rs());
                link(c, i.rd(), ret);
                if (!slot(c, ds)) return;
                c.pc = target;
                call(c, target, depth + 1u);
                if (c.pc != ret) return;
                pc = ret;
                continue;
            }
            case Jr: {
                const std::uint32_t target = compiled ? block.value : w(c, i.rs());
                if (!slot(c, ds)) return;
                c.pc = target;
                // A handler or scheduler may return through another register. These
                // are dispatcher sentinels, never entry points in guest memory.
                if (i.rs() == 31 || target == kHandlerReturn || target == kIdle || (target & kUnwind)) return;
                // A jump through a register: a jump table, or a call that never comes back. Translated code where it lands, the
                // dispatcher decides (it also starts the translation of what is missing); otherwise the interpreter goes on here.
                if (!forced_any && !code_translated(target)) {
                    if (ee::live::nothing_at(target)) [[unlikely]] return missing_code(c, target);
                    interp_note_miss(target);
                    pc = target;
                    check = false;
                    break;
                }
                [[clang::musttail]] return dispatch(c, 0u, depth);
            }
            case J:
                if (!slot(c, ds)) return;
                if (jump(c, t, i.pc, pc) == Go::Return) return;
                check = true;
                break;
            default:
                if (recomp::flow(i.op) == Flow::BranchLikely) {
                    if ((compiled ? block.value != 0 : condition(c, i))) {
                        if (!slot(c, ds)) return;
                        if (jump(c, t, i.pc, pc) == Go::Return) return;
                        check = true;
                    } else {
                        pc = ret;
                        continue;
                    }
                } else {
                    const bool go = (compiled ? block.value != 0 : condition(c, i));
                    if (!slot(c, ds)) return;
                    if (go) {
                        if (jump(c, t, i.pc, pc) == Go::Return) return;
                        check = true;
                    } else {
                        pc = ret;
                        continue;
                    }
                }
                break;
            }
            break;
        }
    }
}

}  // namespace ps2
