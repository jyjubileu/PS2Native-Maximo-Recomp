#include "maximo_options.hpp"

#include "maximo_actions.hpp"

#include "ps2/cpu.hpp"
#include "ps2/generated.hpp"
#include "ps2/memory.hpp"
#include "ps2/system.hpp"

#include <atomic>
#include <bit>
#include <cstdio>
#include <mutex>
#include <optional>
#include <utility>

namespace maximo::options {
namespace {

// SLES_517.59 PAL
constexpr std::uint32_t kOptions = 0x00137350, kInitRenderFrame = 0x00132B70;
constexpr std::uint32_t kScreenAdjust = 0x00136E00, kTvAdjust = 0x00136B30, kControls = 0x00136920;
constexpr std::uint32_t kSetSetting = 0x00151720, kSetMonoOut = 0x001AABB0;
constexpr std::uint32_t kMemoryCard = 0x003461C0, kSound = 0x0032D310;
constexpr std::uint32_t kStored = kMemoryCard + 536, kDefault = 0x00253CA8;  // MemorySetting: 10 bytes, the first one its version

enum class State { idle, wanted, open, closed };
std::atomic<bool> g_attached{false}, g_changed{false};
std::atomic<State> g_state{State::idle};
std::atomic<Screen> g_next{Screen::none};
std::mutex g_mutex;
std::optional<Settings> g_change;

void set_reg(ps2::Cpu &cpu, int r, std::uint32_t value) {
    cpu.r[r].d[0] = static_cast<std::uint64_t>(static_cast<std::int64_t>(static_cast<std::int32_t>(value)));
}

bool read(std::uint32_t at, Settings &out) {
    Settings s;
    s.vibration = ps2::ld8(at + 1) != 0;
    s.mono = ps2::ld8(at + 3) != 0;
    s.music = static_cast<std::int8_t>(ps2::ld8(at + 4));
    s.effects = static_cast<std::int8_t>(ps2::ld8(at + 5));
    s.x = static_cast<std::int16_t>(ps2::ld16(at + 6));
    s.y = static_cast<std::int16_t>(ps2::ld16(at + 8));
    const auto within = [](int v, int low, int high) { return v >= low && v <= high; };
    if (!ps2::ld8(kDefault) || ps2::ld8(at) != ps2::ld8(kDefault) || !within(s.music, 0, 100) || !within(s.effects, 0, 100) ||
        !within(s.x, -32, 32) || !within(s.y, -32, 32)) return false;
    out = s;
    return true;
}

// Both hooks call game functions that may give the thread away in the middle, so what they must remember is on the game's stack
// and the called function returns to the hook's own address: `ra` there is how a hook knows it is being returned to.
constexpr std::uint32_t kFrame = 48;
void push(ps2::Cpu &cpu) {
    const auto sp = cpu.r[29].w[0] - kFrame;
    set_reg(cpu, 29, sp);
    ps2::st32(sp, cpu.r[31].w[0]);
    for (int i = 0; i < 3; ++i) ps2::st32(sp + 4 + 4 * i, cpu.r[4 + i].w[0]);
}
void pop(ps2::Cpu &cpu) {
    const auto sp = cpu.r[29].w[0];
    set_reg(cpu, 31, ps2::ld32(sp));
    for (int i = 0; i < 3; ++i) set_reg(cpu, 4 + i, ps2::ld32(sp + 4 + 4 * i));
    set_reg(cpu, 29, sp + kFrame);
}
bool call(ps2::Cpu &cpu, std::uint32_t depth, std::uint32_t target, std::uint32_t back) {
    set_reg(cpu, 31, back);
    ps2::call(cpu, target, depth);
    return true;
}
constexpr std::uint32_t kStep = 16, kX = 20, kY = 24, kSettings = 32;  // in the frame, after ra and a0 to a2

}  // namespace

void attach() { g_attached = true; }
bool wanted() { return g_state == State::wanted; }
void opened() { g_state = State::open; }
bool from_game() { return g_state == State::open; }
void closed(Screen next) {
    if (g_state != State::open) return;
    g_next = next;
    g_state = State::closed;
}

bool current(Settings &out) {
    std::lock_guard lock(g_mutex);
    if (!g_change) return read(kStored, out);
    out = *g_change;
    return true;
}
bool music_playing() { Settings s; return read(kStored, s) && ps2::ld32(kSound + 0x1C) && !ps2::ld32(kSound + 0x2E50); }  // the music; the voice stream
bool defaults(Settings &out) { return read(kDefault, out); }
void change(const Settings &to) {
    std::lock_guard lock(g_mutex);
    g_change = to;
    g_changed = true;
}

bool options_screen(ps2::Cpu &cpu, std::uint32_t depth) {
    const bool back = cpu.r[31].w[0] == kOptions;
    if (!back) {
        if (!g_attached) return false;
        push(cpu);
        ps2::st32(cpu.r[29].w[0] + kStep, 0);
        g_state = State::wanted;
        std::fprintf(stderr, "[options] OPTIONS opens the F1 menu\n");
    }
    const auto sp = cpu.r[29].w[0];
    const auto self = ps2::ld32(sp + 4);
    if (ps2::ld32(sp + kStep) == static_cast<std::uint32_t>(Screen::adjust)) {  // SCREEN ADJUST put the new position there and shows it already
        ps2::st16(kStored + 6, static_cast<std::uint16_t>(ps2::ld32(sp + kX)));
        ps2::st16(kStored + 8, static_cast<std::uint16_t>(ps2::ld32(sp + kY)));
    }
    if (ps2::ld32(sp + kStep)) g_state = State::wanted;  // back from one of the game's screens: F1 again
    ps2::st32(sp + kStep, 0);

    set_reg(cpu, 4, self);
    if (g_state == State::wanted || g_state == State::open) {  // F1 opens, and holds the game, at the end of a frame
        set_reg(cpu, 5, 0);
        set_reg(cpu, 6, 0);
        return call(cpu, depth, kInitRenderFrame, kOptions);
    }
    // closed, or a state saved here and loaded later
    g_state = State::idle;
    const auto next = g_next.exchange(Screen::none);
    if (next == Screen::none) {
        pop(cpu);
        set_reg(cpu, 2, 0);
        cpu.pc = cpu.r[31].w[0];
        return true;
    }
    ps2::st32(sp + kStep, static_cast<std::uint32_t>(next));
    if (next == Screen::adjust) {
        Settings s;
        current(s);
        ps2::st32(sp + kX, static_cast<std::uint32_t>(s.x));
        ps2::st32(sp + kY, static_cast<std::uint32_t>(s.y));
        set_reg(cpu, 5, sp + kX);
        set_reg(cpu, 6, sp + kY);
    }
    std::fprintf(stderr, "[options] F1 opens the game's screen %d\n", static_cast<int>(next));
    return call(cpu, depth, next == Screen::adjust ? kScreenAdjust : next == Screen::tv ? kTvAdjust : kControls, kOptions);
}

bool frame_start(ps2::Cpu &cpu, std::uint32_t depth) {
    if (cpu.r[31].w[0] == kInitRenderFrame) {
        const auto sp = cpu.r[29].w[0];
        if (ps2::ld32(sp + kStep) == 0) {
            ps2::st32(sp + kStep, 1);
            set_reg(cpu, 4, kSound);
            set_reg(cpu, 5, ps2::ld8(sp + kSettings + 3));
            return call(cpu, depth, kSetMonoOut, kInitRenderFrame);
        }
        pop(cpu);
        return false;  // the frame starts now
    }
    if (!g_changed.load(std::memory_order_acquire)) return false;
    std::optional<Settings> to;
    {
        std::lock_guard lock(g_mutex);
        g_changed = false;
        to = std::exchange(g_change, std::nullopt);
    }
    if (Settings now; !to || !read(kStored, now)) return false;
    push(cpu);
    const auto sp = cpu.r[29].w[0], at = sp + kSettings;
    ps2::st32(sp + kStep, 0);
    for (std::uint32_t i = 0; i < 10; ++i) ps2::st8(at + i, ps2::ld8(kStored + i));
    ps2::st8(at + 1, to->vibration);
    ps2::st8(at + 3, to->mono);
    ps2::st8(at + 4, static_cast<std::uint8_t>(to->music));
    ps2::st8(at + 5, static_cast<std::uint8_t>(to->effects));
    ps2::st16(at + 6, static_cast<std::uint16_t>(to->x));
    ps2::st16(at + 8, static_cast<std::uint16_t>(to->y));
    std::fprintf(stderr, "[options] sound %s, music %d, effects %d, vibration %d, screen %d,%d\n", to->mono ? "mono" : "stereo", to->music, to->effects,
                 to->vibration, to->x, to->y);
    set_reg(cpu, 4, kMemoryCard);
    set_reg(cpu, 5, at);
    return call(cpu, depth, kSetSetting, kInitRenderFrame);
}

// The menu keeps the chosen line in s2 and FontManager's list of texts (0x00345490: how many there are) in the order of the lines. The
// disc's own lines are at -140, -165 and -190, centred, in style 7 when not chosen.
constexpr std::uint32_t kFonts = 0x00345490, kAddText = 0x00133490, kTextFrame = 48, kTextMark = 0x54495845;

bool title_lines(ps2::Cpu &cpu, std::uint32_t depth, std::uint32_t site) {
    const auto lines = ps2::ld32(kFonts), sp = cpu.r[29].w[0];
    if (lines == 4 && ps2::ld32(sp + 32) == kTextMark) {  // back from the call below
        ps2::st32(sp + 32, 0);
        set_reg(cpu, 29, sp + kTextFrame);
        return false;
    }
    if (lines != 3) return false;
    const auto at = sp - kTextFrame;  // the text, on the game's stack: the game makes a mesh of it and keeps no pointer
    const char *text = actions::exit_text();
    std::uint32_t i = 0;
    do ps2::st8(at + i, static_cast<std::uint8_t>(text[i]));
    while (text[i++] && i < 32);
    ps2::st32(at + 32, kTextMark);
    set_reg(cpu, 29, at);
    set_reg(cpu, 4, kFonts);
    set_reg(cpu, 5, at);
    set_reg(cpu, 6, 0);
    set_reg(cpu, 7, 7);
    set_reg(cpu, 8, 1);
    cpu.f[12] = 0;
    cpu.f[13] = std::bit_cast<std::uint32_t>(-215.0f);
    return call(cpu, depth, kAddText, site);
}

bool title_step(ps2::Cpu &cpu) {
    if (ps2::ld32(kFonts) != 4) return false;
    set_reg(cpu, 18, (cpu.r[18].w[0] + cpu.r[2].w[0]) & 3u);
    return true;
}

void title_exit() {
    ps2::flush_memory_card();
    ps2::halt("EXIT GAME");
}

}  // namespace maximo::options
