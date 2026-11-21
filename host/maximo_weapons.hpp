#pragma once

#include <array>
#include <cstdint>
#include <mutex>

namespace maximo {

struct WheelView {
    bool open = false;
    int selected = -1;
    int equipped = -1;
    unsigned available = 0;
    bool operator==(const WheelView &) const = default;
};

// The window owns physical input. The emulation thread observes the guest and
// supplies pad samples while the wheel or its inventory transaction owns port 1.
class WeaponWheel {
public:
    bool supported() const;
    bool open();
    void select(int weapon);
    void stick(int x, int y);
    void release();
    void cancel();
    bool captures_pad() const;
    WheelView view() const;
    void frame();

private:
    struct State {
        bool supported = false;
        std::uint32_t player = 0;
        std::uint32_t mode = 0, next_mode = 0;
        std::uint32_t menu_step = 0, cursor = 0;
        bool idle_player = false;
        int equipped = -1;
        unsigned available = 0;
        std::array<int, 4> slots{-1, -1, -1, -1};
        bool gameplay() const;
        bool inventory() const;
    };
    enum class Phase { idle, wheel, begin, entering, navigate, moving, equip, exiting, recovery };

    static State inspect();
    void finish(const char *outcome);
    void pulse(std::uint16_t buttons, std::uint64_t frame);
    void advance(std::uint64_t frame);
    void exit_inventory(std::uint64_t frame, bool success);

    mutable std::mutex mutex_;
    State state_{};
    Phase phase_ = Phase::idle;
    int selected_ = -1;
    int target_ = -1;
    std::uint32_t player_ = 0, moving_from_ = 0;
    std::uint64_t previous_frame_ = 0, deadline_ = 0, press_until_ = 0, next_input_ = 0;
    std::uint16_t buttons_ = 0;
    unsigned moves_ = 0;
    bool cancelled_ = false, equipped_ = false;
};

}  // namespace maximo
