#include "maximo_weapons.hpp"

#include "ps2/memory.hpp"
#include "ps2/system.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace maximo {
namespace {

// PAL SLES_517.59. The Inventory Confirm path at 0x1441b0 reads these rows,
// and calls the game's equipment routine at 0x15c860 via the player global.
constexpr std::uint32_t kEquipmentPlayer = 0x0032bfac;
constexpr std::uint32_t kInventoryProfile = 0x00307fc8;
constexpr std::uint32_t kActivePlayer = 0x0034a1e4;
constexpr std::uint32_t kMode = 0x00345490, kNextMode = kMode + 4;
constexpr std::uint32_t kInventoryPhase = 0x00345734, kCursor = kInventoryPhase + 4;
constexpr std::uint32_t kEquipped = 0x1fc, kAction = 0x260;
constexpr std::array<std::uint32_t, 4> kSlots{0x22b, 0x22c, 0x23b, 0x23c};
constexpr std::array<std::uint32_t, 4> kPositions{0, 1, 12, 13};
constexpr std::uint16_t kSelect = 0x0001, kUp = 0x0010, kRight = 0x0020, kDown = 0x0040,
                        kLeft = 0x0080, kTriangle = 0x1000, kCross = 0x4000;

bool pal_inventory() {
    return ps2::ld32(0x001441b0) == 0x27bdffc0 && ps2::ld32(0x001441b4) == 0x30a24000 &&
           ps2::ld32(0x0014431c) == 0x0080902d && ps2::ld32(0x0015c87c) == 0x80c60005 &&
           ps2::ld32(0x00167710) == 0xae5001fc;
}

void drive_pad(std::uint16_t buttons) {
    ps2::set_pad_buttons(buttons);
    for (int i = 0; i < 4; ++i) ps2::set_pad_axis(i, 0x80);
    ps2::set_pad_pressure(8, 0xff);
    ps2::set_pad_pressure(9, 0xff);
}

}  // namespace

bool WeaponWheel::State::gameplay() const {
    return player && mode == 0 && next_mode == 0 && menu_step == 0xffffffffu && idle_player;
}

bool WeaponWheel::State::inventory() const {
    return player && mode == 5 && next_mode == 5 && menu_step == 1;
}

WeaponWheel::State WeaponWheel::inspect() {
    State state;
    state.supported = pal_inventory();
    if (!state.supported) return state;
    const auto player = ps2::ld32(kEquipmentPlayer);
    if (player < 0x00500000 || player > ps2::kRamSize - 0x340 || (player & 3u) ||
        ps2::ld32(kInventoryProfile) != player + 0x1d0) return state;

    const auto equipped = ps2::ld32(player + kEquipped);
    if (equipped >= 4) return state;
    for (std::size_t i = 0; i < state.slots.size(); ++i) {
        const auto weapon = ps2::ld8(player + kSlots[i]);
        if (weapon == 0xff) continue;
        if (weapon >= 4 || weapon / 2u != i / 2 || (state.available & (1u << weapon))) return state;
        state.slots[i] = weapon;
        state.available |= 1u << weapon;
    }
    if (!(state.available & (1u << equipped))) return state;

    state.player = player;
    state.equipped = static_cast<int>(equipped);
    state.mode = ps2::ld32(kMode);
    state.next_mode = ps2::ld32(kNextMode);
    state.menu_step = ps2::ld32(kInventoryPhase);
    state.cursor = ps2::ld32(kCursor);
    state.idle_player = ps2::ld32(kActivePlayer) == player && ps2::ld32(player + kAction) == 0;
    return state;
}

bool WeaponWheel::supported() const {
    std::lock_guard lock(mutex_);
    return state_.supported;
}

bool WeaponWheel::open() {
    std::lock_guard lock(mutex_);
    if (phase_ != Phase::idle || !state_.gameplay()) {
        if (state_.supported && phase_ == Phase::idle)
            std::fprintf(stderr, "[wheel] blocked f=%llu mode=%u step=%08x idle=%d\n",
                         static_cast<unsigned long long>(previous_frame_), state_.mode, state_.menu_step, state_.idle_player);
        return false;
    }
    phase_ = Phase::wheel;
    selected_ = state_.equipped;
    player_ = state_.player;
    drive_pad(0);
    std::fprintf(stderr, "[wheel] open f=%llu equipped=%d available=%x\n",
                 static_cast<unsigned long long>(previous_frame_), state_.equipped, state_.available);
    return true;
}

void WeaponWheel::select(int weapon) {
    std::lock_guard lock(mutex_);
    if (phase_ != Phase::wheel || weapon < 0 || weapon >= 4 || weapon == selected_) return;
    selected_ = weapon;
    std::fprintf(stderr, "[wheel] %s f=%llu weapon=%d\n", (state_.available & (1u << weapon)) ? "highlighted" : "locked",
                 static_cast<unsigned long long>(previous_frame_), weapon);
}

void WeaponWheel::stick(int x, int y) {
    if (std::max(std::abs(x), std::abs(y)) < 13000) return;
    select(std::abs(x) > std::abs(y) ? (x > 0 ? 1 : 2) : (y > 0 ? 3 : 0));
}

void WeaponWheel::release() {
    std::lock_guard lock(mutex_);
    if (phase_ != Phase::wheel) return;
    if (!state_.gameplay() || state_.player != player_ || !(state_.available & (1u << selected_))) {
        finish("unavailable");
    } else if (selected_ == state_.equipped) {
        finish("already-equipped");
    } else {
        target_ = selected_;
        phase_ = Phase::begin;
        moves_ = 0;
        cancelled_ = equipped_ = false;
        next_input_ = 0;
    }
}

void WeaponWheel::cancel() {
    std::lock_guard lock(mutex_);
    if (phase_ == Phase::wheel || phase_ == Phase::begin) finish("cancelled");
    else if (phase_ != Phase::idle) {
        cancelled_ = true;
        press_until_ = 0;
        drive_pad(0);
    }
}

bool WeaponWheel::captures_pad() const {
    std::lock_guard lock(mutex_);
    return phase_ != Phase::idle;
}

WheelView WeaponWheel::view() const {
    std::lock_guard lock(mutex_);
    if (phase_ != Phase::wheel) return {};
    return {true, selected_, state_.equipped, state_.available};
}

void WeaponWheel::finish(const char *outcome) {
    drive_pad(0);
    std::fprintf(stderr, "[wheel] %s f=%llu target=%d equipped=%d\n", outcome,
                 static_cast<unsigned long long>(previous_frame_), target_, state_.equipped);
    phase_ = Phase::idle;
    selected_ = target_ = -1;
    press_until_ = next_input_ = 0;
}

void WeaponWheel::pulse(std::uint16_t buttons, std::uint64_t frame) {
    buttons_ = buttons;
    press_until_ = frame + 4;
    next_input_ = frame + 8;
    std::fprintf(stderr, "[wheel] pad f=%llu buttons=%04x mode=%u cursor=%u\n",
                 static_cast<unsigned long long>(frame), buttons, state_.mode, state_.cursor);
}

void WeaponWheel::exit_inventory(std::uint64_t frame, bool success) {
    equipped_ = success;
    if (!state_.inventory()) {
        finish("interrupted");
        return;
    }
    pulse(kTriangle, frame);
    phase_ = Phase::exiting;
    deadline_ = frame + 90;
}

void WeaponWheel::advance(std::uint64_t frame) {
    if (state_.player != player_) {
        finish("context-changed");
        return;
    }
    if (phase_ == Phase::wheel) {
        if (!state_.gameplay()) finish("context-changed");
        return;
    }
    if (frame < next_input_) return;
    if (phase_ == Phase::begin) {
        if (!state_.gameplay()) {
            finish("blocked");
            return;
        }
        phase_ = Phase::entering;
        deadline_ = frame + 95;
        pulse(kSelect, frame);
        return;
    }
    if (phase_ == Phase::exiting) {
        if (state_.mode == 0 && state_.next_mode == 0 && state_.menu_step == 0xffffffffu) {
            finish(equipped_ && state_.equipped == target_ ? "equipped" : "not-equipped");
        } else if (frame >= deadline_) finish("exit-timeout");
        return;
    }
    if (phase_ == Phase::entering) {
        if (!state_.inventory()) {
            if (frame >= deadline_) finish(cancelled_ ? "cancelled" : "inventory-timeout");
            return;
        }
        phase_ = Phase::navigate;
    }
    if (!state_.inventory()) {
        finish("context-changed");
        return;
    }
    const auto slot = std::find(state_.slots.begin(), state_.slots.end(), target_);
    if (cancelled_ || slot == state_.slots.end() || frame >= deadline_) {
        exit_inventory(frame, false);
        return;
    }
    if (phase_ == Phase::equip) {
        if (state_.equipped == target_) exit_inventory(frame, true);
        return;
    }
    if (phase_ == Phase::moving && state_.cursor == moving_from_) return;
    if (std::find(kPositions.begin(), kPositions.end(), state_.cursor) == kPositions.end()) {
        exit_inventory(frame, false);
        return;
    }
    const auto cursor = kPositions[static_cast<std::size_t>(slot - state_.slots.begin())];
    if (cursor == state_.cursor) {
        phase_ = Phase::equip;
        pulse(kCross, frame);
        return;
    }
    if (++moves_ > 4) {
        exit_inventory(frame, false);
        return;
    }
    moving_from_ = state_.cursor;
    phase_ = Phase::moving;
    if (cursor / 12 != state_.cursor / 12) pulse(cursor < state_.cursor ? kUp : kDown, frame);
    else pulse(cursor < state_.cursor ? kLeft : kRight, frame);
}

void WeaponWheel::frame() {
    if (!ps2::g_options.replay_path.empty()) return;
    const auto state = inspect();
    const auto frame = ps2::frame_count();
    std::lock_guard lock(mutex_);
    state_ = state;
    if (phase_ != Phase::idle) {
        if (previous_frame_ && frame != previous_frame_ + 1) finish("state-loaded");
        else {
            advance(frame);
            if (phase_ != Phase::idle) drive_pad(frame < press_until_ ? buttons_ : 0);
        }
    }
    previous_frame_ = frame;
}

}  // namespace maximo
