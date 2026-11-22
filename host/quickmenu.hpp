#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace quickmenu {

enum class Tab { graphics, controls, system };
enum class Command {
    none, resume, save, load, report, look, renderer, scale, sharp_2d, fullscreen, sync, fps, current_field, area_reduction, keys, quit,
    keyboard, gamepad, key_edit, pad_edit, wheel_pad, weapon_switch, deadzone, sensitivity, left_reference_gain, invert, rumble, reset_keys, reset_pad,
    apply, cancel, defaults
};

struct Row {
    Command command;
    std::string label, value, detail;
    bool adjustable = false;
    bool enabled = true;
    int index = 0;
};

struct View {
    std::vector<Row> rows;
    std::string profile, note;
    bool settings = false;
};

struct Selection {
    Command command = Command::none;
    int index = 0;
    int step = 1;
};

// Straight RGBA, red in the low byte, positioned in physical window pixels.
struct Picture {
    std::vector<std::uint32_t> rgba;
    int width = 0, height = 0, x = 0, y = 0;
};

void draw_weapon_wheel(int window_width, int window_height, int selected, int equipped,
                       unsigned available, Picture &out);

class Menu {
public:
    bool is_open() const { return open_; }
    void open();
    void close() { open_ = false; }
    Tab tab() const { return tab_; }
    void switch_tab(int step);
    void reset_selection() { selected_ = top_ = 0; }
    void move(int step);
    Selection side(int step);
    Selection choose() const;
    bool select_at(int x, int y);
    Selection click(int x, int y);
    void draw(int window_width, int window_height, View view, Picture &out, bool wide_canvas = true);

    // Short-lived notices use the same canvas as the menu.
    static void draw_note(int window_width, int window_height, const std::string &text, Picture &out,
                          bool centered = true);

private:
    struct Rect {
        int x = 0, y = 0, w = 0, h = 0;
        bool contains(int px, int py) const { return px >= x && py >= y && px < x + w && py < y + h; }
    };
    void set_tab(Tab tab);

    bool open_ = false;
    Tab tab_ = Tab::graphics;
    int selected_ = 0, top_ = 0;
    View view_;
    std::array<Rect, 3> tabs_, buttons_;
    std::vector<Rect> visible_, decrease_;
};

}  // namespace quickmenu
