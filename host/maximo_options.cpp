#include "maximo_options.hpp"
#include "maximo_debug.hpp"
#include "maximo_models.hpp"
#include "maximo_hud.hpp"
#include "maximo_random.hpp"

#include "maximo_actions.hpp"

#include "ps2/cpu.hpp"
#include "ps2/disc.hpp"
#include "ps2/generated.hpp"
#include "ps2/memory.hpp"
#include "ps2/system.hpp"

#include <algorithm>
#include <atomic>
#include <bit>
#include <cstdio>
#include <cstdlib>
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
bool music_playing() {  // OPTIONS is always over the title or a pause, where the game itself lets the sound go on, even with a voice waiting
    Settings s;
    return read(kStored, s) && ps2::ld32(kSound + 0x1C) && (from_game() || !ps2::ld32(kSound + 0x2E50));  // the music; the voice stream
}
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
    maximo::random::frame();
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

std::uint32_t g_title_line = 0;
void title_place(ps2::Cpu &cpu) {  // FontManager::DisplayString(text, ., height): 9 is the title's menu, a line higher to make room for MODEL ROOM
    if (cpu.r[5].w[0] == 9 && debug::g_on) set_reg(cpu, 7, 25);
}
bool title_lines(ps2::Cpu &cpu, std::uint32_t depth, std::uint32_t site) {
    const auto lines = ps2::ld32(kFonts);
    if (lines > 3 && ps2::ld32(cpu.r[29].w[0] + 32) == kTextMark) {  // back from the call below
        ps2::st32(cpu.r[29].w[0] + 32, 0);
        set_reg(cpu, 29, cpu.r[29].w[0] + kTextFrame);
        if (lines != 4 || !debug::g_on) return false;
    } else if (lines != 3) return false;
    if (lines == 3) g_title_line = 0, models::leave();
    const auto at = cpu.r[29].w[0] - kTextFrame;  // the text, on the game's stack: the game makes a mesh of it and keeps no pointer
    const char *text = lines == 3 ? actions::exit_text() : actions::room_text();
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
    cpu.f[13] = std::bit_cast<std::uint32_t>(lines == 3 ? -215.0f : -190.0f);
    return call(cpu, depth, kAddText, site);
}

bool title_step(ps2::Cpu &cpu) {
    const auto lines = ps2::ld32(kFonts);
    if (lines != 4 && lines != 5) return false;
    // MODEL ROOM is the last text, 4, and is shown before EXIT GAME, 3
    const auto swap = [&](std::uint32_t l) { return lines == 5 && l > 2 ? 7 - l : l; };
    const auto line = swap((swap(cpu.r[18].w[0]) + cpu.r[2].w[0] + lines) % lines);
    if (line == 4) set_reg(cpu, 17, 0x7FFFFFFF);  // the frames until the demonstration, whose answer is 4 too: it waits on this line
    else if (g_title_line == 4) set_reg(cpu, 17, 20 * 60);
    set_reg(cpu, 18, g_title_line = line);
    return true;
}

bool title_room(ps2::Cpu &cpu) {
    if (g_title_line != 4) return false;
    g_title_line = 0;
    models::enter_from_title();
    ps2::st8(0x0032C0C4, 0);                // the resource pack is read again
    ps2::st32(cpu.r[28].w[0] - 0x7C10, 0);  // as NEW GAME leaves it, without the opening movie
    ps2::st32(0x00313770 + 0x19A78, models::kRoomLevel);
    ps2::st32(0x00313770 + 0x19A70, 0);
    set_reg(cpu, 2, 4);
    return true;
}

void title_exit() {
    ps2::flush_memory_card();
    ps2::halt("EXIT GAME");
}

// The pause menu. Its state (MaximoMain + 0x19A84) is the chosen line, 0 to 2, and then 3/4 "save game?" YES/NO, 5 to 7 "quit game?" and
// its YES/NO, 8 to 10 the save screen. Without "save game?" 3 and 4 are lines too, and the game's own code for them does the rest: Cross
// on 3 opens the card's screen and on 4 asks "quit game?". That screen is the load one when kCard says so.
constexpr std::uint32_t kPauseDisplay = 0x0013FF10, kDisplayString = 0x001335A0, kRemoveAll = 0x00133180, kQuitGame = 0x00139BD0;
constexpr std::uint32_t kInitLoadGame = 0x00153760, kLoadGame = 0x00153680;
constexpr std::uint32_t kPauseState = 0x19A84, kPauseNodes = 0x19A88, kCard = kPauseNodes + 16;  // the fifth line's node: free while the card is on
constexpr std::uint32_t kLoading = 0x4C4F4144, kLoaded = 0x4C4F4145, kPauseLines = 5;
constexpr std::uint32_t kLineFrame = 64, kLineText = 16;  // ra, this, the chosen line, the line being made; the text

bool pause_lines(ps2::Cpu &cpu, std::uint32_t depth) {
    if (cpu.r[31].w[0] != kPauseDisplay) {
        const auto self = cpu.r[4].w[0];
        auto chosen = cpu.r[5].w[0];
        if (ps2::ld32(self + kPauseState) == 5) {  // back from the card's screen: the menu again, not "quit game?"
            chosen = ps2::ld32(self + kCard) == kLoading ? 3 : 2;
            ps2::st32(self + kPauseState, chosen);
        }
        const auto sp = cpu.r[29].w[0] - kLineFrame;
        ps2::st32(sp, cpu.r[31].w[0]);
        ps2::st32(sp + 4, self);
        ps2::st32(sp + 8, chosen);
        ps2::st32(sp + 12, 0);
        set_reg(cpu, 29, sp);
    } else {
        const auto sp = cpu.r[29].w[0], line = ps2::ld32(sp + 12), node = cpu.r[2].w[0];
        if (line < kPauseLines) {
            ps2::st32(ps2::ld32(sp + 4) + kPauseNodes + 4 * line, node);
            ps2::st32(node + 8, std::bit_cast<std::uint32_t>(line == ps2::ld32(sp + 8) ? 1.0f : 0.5f));
            ps2::st16(node + 6, 4);  // the pause's texts, which the game takes away when it goes on
        }
        ps2::st32(sp + 12, line + 1);
    }
    const auto sp = cpu.r[29].w[0], line = ps2::ld32(sp + 12);
    if (line > kPauseLines) {
        set_reg(cpu, 31, ps2::ld32(sp));
        set_reg(cpu, 29, sp + kLineFrame);
        cpu.pc = cpu.r[31].w[0];
        return true;
    }
    set_reg(cpu, 4, kFonts);
    if (line < 2 || line == kPauseLines) {  // the disc's Continue, Options and, last, PAUSE, which came with its third line
        set_reg(cpu, 5, line < 2 ? line + 1 : 4);
        for (int r = 6; r <= 8; ++r) set_reg(cpu, r, 0);
        return call(cpu, depth, kDisplayString, kPauseDisplay);
    }
    const char *text = actions::pause_text(static_cast<int>(line) - 2);
    std::uint32_t i = 0;
    do ps2::st8(sp + kLineText + i, static_cast<std::uint8_t>(text[i]));
    while (text[i++] && i < kLineFrame - kLineText);
    set_reg(cpu, 5, sp + kLineText);
    set_reg(cpu, 6, 0);  // colour, style and place of the disc's third line, and the same 40 between lines
    set_reg(cpu, 7, 0);
    set_reg(cpu, 8, 1);
    cpu.f[12] = 0;
    cpu.f[13] = std::bit_cast<std::uint32_t>(40.0f - 40.0f * static_cast<float>(line));
    return call(cpu, depth, kAddText, kPauseDisplay);
}

Pause pause_choice(ps2::Cpu &cpu) {
    const auto self = cpu.r[18].w[0], line = ps2::ld32(self + kPauseState), pushed = cpu.r[16].w[0];
    if (!(ps2::ld32(self + 0x19A7C) & 3) || line < 2 || line > 4) return Pause::game;
    if (pushed & 0x4000) {
        if (line != 4) ps2::st32(self + kCard, line == 3 ? kLoading : 0);
        if (line == 2) ps2::st32(self + kPauseState, 3);
        return Pause::game;
    }
    if (line == 2) return Pause::game;
    if (pushed & 8) return Pause::resume;
    set_reg(cpu, 4, line);
    return Pause::move;
}

bool pause_step(ps2::Cpu &cpu) {
    const auto at = cpu.r[18].w[0] + kPauseState;
    ps2::st32(at, (ps2::ld32(at) + cpu.r[3].w[0] + kPauseLines) % kPauseLines);
    set_reg(cpu, 1, 0x20000);
    return true;
}

bool pause_quit(ps2::Cpu &cpu, std::uint32_t depth) {
    if (!ps2::ld32(kFonts)) return false;
    set_reg(cpu, 4, kFonts);
    set_reg(cpu, 5, 0);
    return call(cpu, depth, kRemoveAll, 0x001404C0);
}

bool pause_answer(ps2::Cpu &cpu, std::uint32_t depth, bool &stay) {
    const auto self = cpu.r[18].w[0];
    stay = false;
    if (ps2::ld32(self + kPauseState) == 6) return false;
    if (!ps2::ld32(kFonts)) {
        set_reg(cpu, 4, self);
        set_reg(cpu, 5, 4);
        return call(cpu, depth, kPauseDisplay, 0x00140568);
    }
    ps2::st32(self + kPauseState, 4);
    stay = true;
    return false;
}

// Called by the pause with `this` in s2; the map's save screen has other return addresses.
bool card_open(ps2::Cpu &cpu, std::uint32_t depth) {
    if (cpu.r[31].w[0] != 0x001406C8 || ps2::ld32(cpu.r[18].w[0] + kCard) != kLoading) return false;
    ps2::call(cpu, kInitLoadGame, depth);
    return true;
}
bool card_run(ps2::Cpu &cpu, std::uint32_t depth) {
    if (cpu.r[31].w[0] != 0x00140718 || ps2::ld32(cpu.r[18].w[0] + kCard) != kLoading) return false;
    ps2::call(cpu, kLoadGame, depth);
    return true;
}
bool card_done(ps2::Cpu &cpu, std::uint32_t depth) {
    const auto self = cpu.r[18].w[0];
    if (ps2::ld32(self + kPauseState) == kLoaded) {  // back from the call below
        set_reg(cpu, 2, ~0u);
        return false;
    }
    // 11 is also what a card that failed gives in the end, with its command (+0x1DC) taken away
    if (ps2::ld32(self + kCard) != kLoading || cpu.r[2].w[0] != 11 || !ps2::ld32(kMemoryCard + 0x1DC)) return false;
    ps2::st32(self + kPauseState, kLoaded);
    std::fprintf(stderr, "[pause] game loaded: leaving the level\n");
    set_reg(cpu, 4, self);
    return call(cpu, depth, kQuitGame, 0x00140718);
}
bool player_point(ps2::Cpu &cpu, std::uint32_t depth) { return debug::player_point(cpu, depth); }
bool life_point(ps2::Cpu &cpu, std::uint32_t) { return debug::life_point(cpu); }
void loaded_game(ps2::Cpu &cpu) {
    if (debug::level_point(cpu)) return;
    const auto self = cpu.r[16].w[0];
    if (ps2::ld32(self + kPauseState) != kLoaded || ps2::ld32(self + 0x19A74) != 6) return;
    ps2::st32(self + kPauseState, 0);
    // what the title's LOAD GAME leaves (0x00138590 and 0x00139AC0)
    ps2::st32(cpu.r[28].w[0] - 0x7C10, 0);
    ps2::st32(self + 0x19A78, std::min<std::uint32_t>(ps2::ld8(kMemoryCard + 0x22C), 19));
    ps2::st32(self + 0x19A74, 4);
    ps2::st32(self + 0x19A70, 7);
}

// PCDFile::ReadData and ReadEx read 32 KB at a time and call Interface::LoadingDisplay while they wait. It draws "Loading" and waits for
// the next vblank, so a load took a whole frame per 32 KB, which the disc gives in 3.6 ms. Now a read draws it once every kEvery vblanks
// (gCDSVBlankCount) and goes on in between, and the drive answers faster (disc.hpp fast_reads). The other callers (sound, IOP files) keep the wait. PS2_MAXIMO_FAST_LOAD=0: as the game did it.
bool loading_display(ps2::Cpu &cpu, std::uint32_t) {
    static const bool on = [] {
        const char *v = std::getenv("PS2_MAXIMO_FAST_LOAD");
        return !(v && v[0] == '0');
    }();
    constexpr std::uint32_t kVBlankCount = 0x00308370, kEvery = 4;
    static std::uint32_t drawn = 0;  // not in save states: after loading one the difference is large or wraps, which draws
    const auto ra = cpu.r[31].w[0];
    if (!on || (ra != 0x0012C0DC && ra != 0x0012C16C && ra != 0x0012C378)) return false;
    const auto now = ps2::ld32(kVBlankCount);
    ps2::disc::fast_reads();
    if (const auto passed = now - drawn; passed >= kEvery) {
        drawn = now;
        // FontManager::RenderWarning moves the brightness one step a drawing: add the steps of the drawings left out, to pulse at the game's speed
        const auto font = cpu.r[4].w[0] + 128u, up = font + 289u, level = font + 292u;
        const auto step = std::bit_cast<float>(ps2::ld32(0x00307C50));
        for (std::uint32_t i = 1; i < passed && passed <= 30; ++i) {
            const float v = std::bit_cast<float>(ps2::ld32(level)) + (ps2::ld8(up) ? step : -step);
            ps2::st32(level, std::bit_cast<std::uint32_t>(v));
            if (v >= 1.0f) ps2::st8(up, 0);
            else if (v <= 0.0f) ps2::st8(up, 1);
        }
        return false;
    }
    cpu.pc = ra;
    return true;
}

void map_text(ps2::Cpu &cpu, std::uint32_t site) {
    const std::uint32_t text = cpu.r[2].w[0];  // FontNode: its letters (0x40 bytes each, half their size at +0x30) and how many (+4)
    if (text < 0x00100000u || text >= 0x02000000u - 8 || (text & 3u) || ps2::ld16(text + 4) != 2) return;
    const std::uint32_t letters = ps2::ld32(text);
    if (letters < 0x00100000u || letters >= 0x02000000u - 0x80 || (letters & 3u)) return;
    const bool right = site == 0x0013DB64u;  // "a   L1", then "R1   a"
    const std::uint32_t a = letters + (right ? 0x40u : 0u), button = letters + (right ? 0u : 0x40u);
    ps2::st32(a + 0x30, 0);
    ps2::st32(a + 0x34, 0);
    // With its chest or card (maximo_hud.cpp). shortcut: a change of shape with the map open reaches the button at the next level chosen.
    ps2::st32(button, std::bit_cast<std::uint32_t>(std::bit_cast<float>(ps2::ld32(button)) + maximo::hud::side_move(right)));
}

void map_chest(ps2::Cpu &cpu) {
    const std::uint32_t x = cpu.r[29].w[0] + 432 + 0x30;  // the matrix just made on the stack: the chest and its sparks go by it
    ps2::st32(x, std::bit_cast<std::uint32_t>(std::bit_cast<float>(ps2::ld32(x)) + maximo::hud::side_move(false)));
}

}  // namespace maximo::options
