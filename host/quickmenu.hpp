#pragma once

#include <array>
#include <cstdint>
#include <iterator>
#include <string>
#include <vector>

namespace quickmenu {

enum class Tab { game, screen, graphics, controls, mods, system };
enum class Command {
    none, resume, save, load, report, renderer, scale, anisotropic, fullscreen, sync, fps, keys, quit,
    keyboard, gamepad, key_edit, pad_edit, weapon_switch, deadzone, sensitivity, invert, mouse_invert, mouse_sensitivity, rumble, reset_keys, reset_pad,
    apply, cancel, defaults, anti_aliasing, cas, cas_strength, aspect, fmv_aspect, menu_aspect, scene_bars, hud_size, camera_mode, pad_icons,
    ao_mode, ao_quality, ao_intensity, ao_radius, ao_temporal, dyn_light, effect_light, bloom_strength, color_grade_strength, fog, particles, depth_of_field, bounce_light, water_reflection, reset_lighting, ui_language,
    game_sound, game_music, game_effects, game_vibration, game_adjust, game_tv, game_controls, game_defaults,
    sword_hud, random_enemies, sword_drops, sword, debug_menu, debug_section, debug_reset, debug_hud, debug_plain, debug_effect,
    debug_level, debug_go, debug_again, debug_checkpoint, debug_keep, debug_return, debug_god, debug_item, debug_weapon, debug_weapons, debug_all_items,
    debug_freeze, debug_step, debug_speed, debug_fly, debug_show, debug_enemies,
    debug_group, debug_kind, debug_variant, debug_count, debug_where, debug_faces, debug_parked, debug_create, debug_made, debug_remove, debug_remove_all, debug_sword, debug_sword_put, debug_skin, debug_topic,
    models_enter, models_world, models_load, models_kind, models_model, models_motion, models_turn, models_hide, skin, skin_wear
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
    bool pad = false;  // the last input came from a controller: its buttons go in the help line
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

// The Debug Menu's panel, over the game: lines of text (one that starts with '!' in the warning colour) and the time of the last frames.
// With `menu`, its tabs and rows stand above them, for the mouse: `hits` gets where they are, in window pixels.
struct DebugMenu {
    struct Hit { int x, y, w, h, row, step; };  // row: -1, -2, ... the tabs
    std::vector<std::string> tabs;
    int tab = 0, hover = -1;  // hover: a row
    std::vector<Row> rows;
    std::string help;
    std::vector<Hit> hits;
    int x = 0, y = 0, w = 0, h = 0;  // the panel
};
void draw_debug(int window_width, int window_height, const std::vector<std::string> &lines, const std::vector<float> &ms, float target, Picture &out, DebugMenu *menu = nullptr);
// Lines and texts over the game's picture (-1 to 1 across and down it), under the panel that `out` holds already.
struct Stroke { float x0, y0, x1, y1; std::uint32_t color; };
struct Caption { float x, y; std::string text; };
void draw_over_picture(int window_width, int window_height, bool wide, const std::vector<Stroke> &strokes, const std::vector<Caption> &captions, Picture &out);
bool is_switch(Command command);  // two states, on and off

class Menu {
public:
    bool is_open() const { return open_; }
    void open();
    void close() { open_ = false; }
    Tab tab() const { return tab_; }
    int selected() const { return selected_; }
    Command selected_command() const { return selected_ < static_cast<int>(view_.rows.size()) ? view_.rows[selected_].command : Command::none; }
    void switch_tab(int step);
    bool animated() const { return animated_; }  // the background moves: draw it again and again
    void reset_selection() { selected_ = top_ = 0; }
    void move(int step);
    Selection side(int step);
    Selection choose() const;
    bool select_at(int x, int y);
    bool pointer_at(int x, int y, bool pressed);
    bool release_pointer();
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
    int place_rows(int maximum);
    bool draw_game(int window_width, int window_height, Picture &out, bool wide_canvas);
    bool draw_medieval(int window_width, int window_height, Picture &out, bool wide_canvas);

    static constexpr const char *kTabs[] = {"Jogo", "Tela", "Gráficos", "Controles", "Mods", "Sistema"};
    static constexpr const char *kButtons[] = {"Padrões", "Cancelar", "Aplicar"};

    bool open_ = false;
    bool themed_ = false, animated_ = false;
    int hover_button_ = -1, pressed_button_ = -1;
    Tab tab_ = Tab::game;
    int selected_ = 0, top_ = 0;
    View view_;
    std::array<Rect, std::size(kTabs)> tabs_;
    std::array<Rect, 3> buttons_;
    std::vector<Rect> visible_, decrease_;
};

}  // namespace quickmenu
