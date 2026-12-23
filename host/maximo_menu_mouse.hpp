#pragma once

#include <atomic>
#include <cstdint>
#include <mutex>
#include <vector>

namespace maximo {

// Mouse point-and-click for the PAL menus (SLES_517.59). The host posts mouse acts in 640x448 frame coordinates (the 4:3 game image);
// the emulation thread reads the menu state from RAM in extra_buttons (called at each port 1 poll, runtime/src/iop/sio2.cpp) and answers
// with d-pad / button pulses. Window and headless runs share that one injection point (PS2_MENU_MOUSE_SCRIPT drives it without a window).
class MenuMouse {
public:
    enum class Act { move, left, right, wheel_up, wheel_down };
    struct Item;
    struct Menu;

    // sets ps2::g_options.port1_extra_buttons unless PS2_MENU_MOUSE=0; returns whether it is on
    static bool install();
    // window/pixel coordinates -> 640x448 frame space; false when outside the 4:3 menu box
    static bool to_frame(int x, int y, int window_w, int window_h, int pixels_w, int pixels_h, bool widescreen, double &fx, double &fy);

    bool active() const { return active_.load(); }
    std::uint16_t back() const { return back_.load(); }  // the pad button that leaves the menu that is up
    void post(Act act, double fx, double fy);
    void cancel();
    void observe();  // vblank: keeps active() fresh when the game does not poll the pad
    std::uint16_t extra_buttons(std::uint16_t buttons, std::uint8_t left_y);

private:
    struct Event {
        Act act;
        double x, y;
    };
    struct Scripted {
        std::uint64_t frame;
        Event ev;
    };
    struct Request {
        bool active = false, waiting = false;
        const Menu *menu = nullptr;
        int target = -1, from = -1, steps = 0;  // target < 0: just the button
        std::uint16_t final_button = 0;
        std::uint64_t at = 0;
    };

    const Menu *detect(int &idx) const;
    void note(std::uint64_t frame, const Menu *m, int idx);
    void feed_script(std::uint64_t frame);
    void handle(const Menu &m, int idx, const Event &ev);
    std::uint16_t step(const Menu &m, int idx, std::uint64_t frame);

    std::mutex lock_;
    std::atomic<bool> active_{false};
    std::atomic<std::uint16_t> back_{0};
    std::vector<Event> events_;
    std::vector<Scripted> script_;
    bool script_read_ = false;
    Request req_{};
    std::uint16_t pulse_ = 0;
    std::uint64_t pulse_at_ = 0;
    const Menu *last_menu_ = nullptr;
    int last_idx_ = -2;
};

MenuMouse &menu_mouse();
bool pal_menus();  // the PAL build's menu code is in memory (SLES_517.59 only)

}  // namespace maximo
