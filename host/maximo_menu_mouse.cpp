#include "maximo_menu_mouse.hpp"

#include "maximo_hud.hpp"

#include "ps2/memory.hpp"
#include "ps2/os.hpp"
#include "ps2/system.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>

namespace maximo {

constexpr std::uint16_t kStart = 1u << 3, kUp = 1u << 4, kRight = 1u << 5, kDown = 1u << 6, kLeft = 1u << 7;
constexpr std::uint16_t kL1 = 1u << 10, kR1 = 1u << 11, kTriangle = 1u << 12, kCross = 1u << 14;
constexpr std::uint64_t kHoldFields = 1, kReleaseFields = 1, kDeadlineFields = 12;
constexpr int kMaxSteps = 24;

// A cell of a menu in 640x448 frame pixels. idx < 0: no list entry, the click is only `btn` (the map screen's icons).
// btn != 0 on an item with idx >= 0: a "value" cell, the click goes to the row and then presses btn instead of Cross.
struct MenuMouse::Item {
    int idx, col, row, x0, x1, y0, y1;
    std::uint16_t btn;
};

struct MenuMouse::Menu {
    const char *name;
    std::uint32_t mode;
    int cond;                       // 0 none, 1 pause open, 2 map screen, 3 inventory open, 4 title menu, 5 difficulty
    std::uint32_t idx_addr;         // 0: the menu has no index
    std::uint32_t idx_lo, idx_hi;
    std::vector<Item> items, values;  // values win over items
    std::uint16_t back, empty, wheel_up, wheel_down;
    int wrap = 0;  // columns, when moving past the last one comes back to the first
};

namespace {

using Item = MenuMouse::Item;
using Menu = MenuMouse::Menu;

constexpr std::uint32_t kMode = 0x00345490, kNextMode = kMode + 4;

Item cell(int idx, int col, int row, int x0, int x1, int yc, int half, std::uint16_t btn = 0) {
    return {idx, col, row, x0, x1, yc - half, yc + half, btn};
}

std::vector<Item> list(std::initializer_list<int> ys, int half, int x0, int x1) {
    std::vector<Item> v;
    int i = 0;
    for (int y : ys) v.push_back(cell(i, 0, i, x0, x1, y, half)), ++i;
    return v;
}

std::vector<Menu> build() {
    std::vector<Menu> t;
    // the title's two steps share the index; 0x1ffe890 says which: 2 the main menu, 4 "select game difficulty"
    t.push_back({"main", 4, 4, 0x01ffe8b0, 0, 3, list({344, 368, 391, 414}, 11, 230, 410), {}, kTriangle, 0, kUp, kDown});
    {
        auto lines = list({321, 344, 368, 391, 414}, 11, 230, 410);
        std::swap(lines[3].idx, lines[4].idx);  // MODEL ROOM is 4 and is shown before EXIT GAME, 3
        t.push_back({"main", 5, 4, 0x01ffe8b0, 0, 4, std::move(lines), {}, kTriangle, 0, kUp, kDown});
    }
    t.push_back({"difficulty", 3, 5, 0x01ffe8b0, 0, 1,
                 {cell(0, 0, 0, 170, 275, 373, 12), cell(1, 1, 0, 330, 410, 373, 12)}, {}, kTriangle, 0, kLeft, kRight});
    {
        const int ys[8] = {145, 178, 210, 243, 275, 308, 340, 372};
        Menu m{"options", 0xE, 0, 0x0032d2b4, 0, 7, list({145, 178, 210, 243, 275, 308, 340, 372}, 16, 100, 340), {}, kTriangle, 0, kUp, kDown};
        m.values = {cell(0, 0, 0, 345, 470, ys[0], 16, kLeft), cell(0, 0, 0, 472, 560, ys[0], 16, kRight),
                    cell(3, 0, 3, 352, 405, ys[3], 16, kLeft), cell(3, 0, 3, 410, 480, ys[3], 16, kRight)};
        for (int r : {1, 2})
            m.values.push_back(cell(r, 0, r, 400, 462, ys[r], 16, kLeft)), m.values.push_back(cell(r, 0, r, 463, 525, ys[r], 16, kRight));
        t.push_back(std::move(m));
    }
    t.push_back({"controls", 0x12, 0, 0, 0, 0, {}, {}, kTriangle, 0, 0, 0});
    t.push_back({"pause", 6, 1, 0x0032d1f4, 0, 4, list({178, 215, 252, 289, 326}, 17, 200, 440), {}, kStart, 0, kUp, kDown});
    // "quit game?", alone on the screen: 6 YES, 7 NO
    t.push_back({"quit-confirm", 3, 1, 0x0032d1f4, 6, 7,
                 {cell(6, 0, 0, 238, 302, 317, 12), cell(7, 1, 0, 315, 385, 317, 12)}, {}, kTriangle, 0, kLeft, kRight});
    {
        // inventory (Select in play): two rows of 12 icons, idx = row * 12 + position from the left (pad: right wraps 11 -> 0)
        Menu m{"inventory", 1, 3, 0x00345738, 0, 35, {}, {}, kTriangle, 0, kUp, kDown};
        const int xs[2][12] = {{47, 102, 145, 192, 240, 287, 335, 405, 452, 492, 541, 588}, {47, 102, 145, 192, 240, 287, 335, 405, 452, 492, 532, 572}};
        const int ys[2][12] = {{115, 135, 103, 103, 103, 103, 103, 103, 127, 100, 103, 103}, {213, 238, 202, 202, 202, 202, 202, 203, 218, 207, 218, 207}};
        for (int r = 0; r < 2; ++r)
            for (int c = 0; c < 12; ++c) m.items.push_back(cell(r * 12 + c, c, r, xs[r][c] - 20, xs[r][c] + 20, ys[r][c], 20));
        // the counters at the top right (31 Death Coin, 32/33 Soul Stone, 34 Koin, 35 Iron Key) are a row above columns 7..11
        // (row -1); 33 is the Soul Stone again, reached from the right: detect() reads it as 32
        const int hud[5] = {405, 461, 0, 519, 572};
        for (int c : {0, 1, 3, 4}) m.items.push_back(cell(31 + c, 7 + c, -1, hud[c] - 25, hud[c] + 25, 48, 22));
        m.wrap = 12;
        t.push_back(std::move(m));
    }
    {
        Menu m{"memcard", 0xC, 0, 0x003463d0, 0, 5, {}, {}, kTriangle, 0, kUp, kDown};
        const int ys[3] = {132, 192, 252}, xs[2][2] = {{100, 300}, {325, 525}};
        for (int c = 0; c < 2; ++c)
            for (int r = 0; r < 3; ++r) m.items.push_back(cell(c * 3 + r, c, r, xs[c][0], xs[c][1], ys[r], 25));
        t.push_back(std::move(m));
    }
    {
        Menu m{"bonus", 0x17, 0, 0x01ffe180, 0, 20, {}, {}, kTriangle, 0, kUp, kDown};
        const int xs[3][2] = {{55, 195}, {245, 395}, {440, 590}}, col2[5] = {0, 1, 4, 5, 6};
        for (int r = 0; r < 8; ++r)
            for (int c = 0; c < 2; ++c) m.items.push_back(cell(c * 8 + r, c, r, xs[c][0], xs[c][1], 122 + 37 * r, 18));
        for (int i = 0; i < 5; ++i) m.items.push_back(cell(16 + i, 2, col2[i], xs[2][0], xs[2][1], 122 + 37 * col2[i], 18));
        t.push_back(std::move(m));
    }
    {
        Menu m{"map", 4, 2, 0, 0, 0, {}, {}, kTriangle, kCross, kLeft, kRight};
        m.values = {cell(-1, 0, 0, 25, 100, 376, 36, kL1), cell(-1, 0, 0, 560, 615, 377, 32, kR1)};
        t.push_back(std::move(m));
    }
    return t;
}

const std::vector<Menu> &menus() {
    static const std::vector<Menu> t = build();
    return t;
}

bool log_on() {
    static const bool on = ps2::os::env("PS2_MENU_LOG") == "1";
    return on;
}

const Item *hit(const Menu &m, double x, double y) {
    for (const auto *list : {&m.values, &m.items})
        for (const Item &i : *list)
            // in 16:9 the inventory's counters go to the edge of the screen (maximo_hud.cpp)
            if (const double at = m.cond == 3 && i.row < 0 && ps2::widescreen() ? x - hud::kCounterShift : x; at >= i.x0 && at <= i.x1 && y >= i.y0 && y <= i.y1) return &i;
    return nullptr;
}

const Item *find_idx(const Menu &m, int idx) {
    for (const Item &i : m.items)
        if (i.idx == idx) return &i;
    return nullptr;
}

}  // namespace

bool pal_menus() {
    // the pause handler's code, as the pause prototype checked (SLES_517.59 only)
    return ps2::ld32(0x0014027c) == 0x8c440000 && ps2::ld32(0x0014032c) == 0xac229a84;
}

MenuMouse &menu_mouse() {
    static MenuMouse m;
    return m;
}

bool MenuMouse::install() {
    if (ps2::os::env("PS2_MENU_MOUSE") == "0") return false;
    ps2::g_options.port1_extra_buttons = [](std::uint16_t buttons, std::uint8_t left_y) {
        return menu_mouse().extra_buttons(buttons, left_y);
    };
    return true;
}

bool MenuMouse::to_frame(int x, int y, int ww, int wh, int pw, int ph, bool wide, double &fx, double &fy) {
    if (ww <= 0 || wh <= 0 || pw <= 0 || ph <= 0) return false;
    // the presenter's rectangle (runtime/src/gs/gpu/gpu.cpp): the largest 16:9 or 4:3 box that fits, centred
    const double aspect = wide ? 16.0 / 9.0 : 4.0 / 3.0;
    const double gw = std::min<double>(pw, ph * aspect), gh = gw / aspect;
    const double u = (x * double(pw) / ww - (pw - gw) / 2) / gw;
    const double v = (y * double(ph) / wh - (ph - gh) / 2) / gh;
    // the menus' 2D is a centred 4:3 box: all of a 4:3 picture, 75% of the width of a 16:9 one
    const double bw = wide ? 0.75 : 1.0;
    fx = ((u - 0.5) / bw + 0.5) * 640.0;
    fy = v * 448.0;
    return fx >= 0 && fx < 640 && fy >= 0 && fy < 448;
}

const MenuMouse::Menu *MenuMouse::detect(int &idx) const {
    idx = 0;
    if (!pal_menus()) return nullptr;
    const auto mode = ps2::ld32(kMode);
    if (ps2::ld32(kNextMode) != mode) return nullptr;
    for (const Menu &m : menus()) {
        // the "mode" is how many texts are on the screen: in the inventory it changes with the lines of each item's hint
        if (m.cond == 3 ? mode == 0 : m.mode != mode) continue;
        // 0x3455d4: a level is loaded (0 on the map and the title screens; 0x32d1ec and 0x3454a0 keep their values after a quit)
        const bool level = ps2::ld32(0x003455d4) != 0;
        if (m.cond == 1 && (ps2::ld32(0x0032d1ec) != 1 || !level)) continue;
        if (m.cond == 2 && level) continue;
        if (m.cond == 3 && (ps2::ld32(0x0032d1ec) != 2 || !level)) continue;
        if ((m.cond == 4 && ps2::ld32(0x01ffe890) != 2) || (m.cond == 5 && ps2::ld32(0x01ffe890) != 4)) continue;
        if (m.idx_addr) {
            const auto v = ps2::ld32(m.idx_addr);
            if (v < m.idx_lo || v > m.idx_hi) continue;
            idx = static_cast<int>(m.cond == 3 && v == 33 ? 32 : v);
        }
        return &m;
    }
    return nullptr;
}

void MenuMouse::note(std::uint64_t frame, const Menu *m, int idx) {
    back_.store(m ? m->back : 0);
    active_.store(m != nullptr);
    if (m == last_menu_ && idx == last_idx_) return;
    last_menu_ = m;
    last_idx_ = idx;
    if (log_on()) std::fprintf(stderr, "[menu-mouse] f=%llu menu=%s idx=%d\n", static_cast<unsigned long long>(frame), m ? m->name : "none", idx);
}

void MenuMouse::observe() {
    std::lock_guard lock(lock_);
    int idx;
    const Menu *m = detect(idx);
    note(ps2::frames_run(), m, idx);
}

void MenuMouse::post(Act act, double fx, double fy) {
    std::lock_guard lock(lock_);
    if (events_.size() < 64) events_.push_back({act, fx, fy});
}

void MenuMouse::cancel() {
    std::lock_guard lock(lock_);
    req_ = {};
    pulse_ = 0;
    events_.clear();
}

void MenuMouse::feed_script(std::uint64_t frame) {
    if (!script_read_) {
        script_read_ = true;
        const std::string s = ps2::os::env("PS2_MENU_MOUSE_SCRIPT");
        std::size_t at = 0;
        while (at < s.size()) {
            const auto end = std::min(s.find(';', at), s.size());
            const std::string item = s.substr(at, end - at);
            at = end + 1;
            unsigned long long f;
            double x, y;
            char act[16] = {};
            if (std::sscanf(item.c_str(), "%llu:%lf,%lf:%15s", &f, &x, &y, act) != 4) continue;
            static const struct { const char *name; Act act; } kActs[] = {{"move", Act::move}, {"left", Act::left}, {"right", Act::right},
                                                                       {"wheelup", Act::wheel_up}, {"wheeldown", Act::wheel_down}};
            for (const auto &a : kActs)
                if (std::string(act) == a.name) script_.push_back({f, {a.act, x, y}});
        }
        std::stable_sort(script_.begin(), script_.end(), [](const Scripted &a, const Scripted &b) { return a.frame < b.frame; });
    }
    std::size_t n = 0;
    while (n < script_.size() && script_[n].frame <= frame) events_.push_back(script_[n++].ev);
    script_.erase(script_.begin(), script_.begin() + static_cast<std::ptrdiff_t>(n));
}

void MenuMouse::handle(const Menu &m, int idx, const Event &ev) {
    const auto request = [&](int target, std::uint16_t button) {
        if (button == 0 && req_.active && req_.target == target) return;
        req_ = {};
        req_.active = true;
        req_.menu = &m;
        req_.target = target;
        req_.final_button = button;
        req_.at = 0;
        if (log_on())
            std::fprintf(stderr, "[menu-mouse] f=%llu request menu=%s idx=%d target=%d button=%04x\n", static_cast<unsigned long long>(ps2::frames_run()),
                         m.name, idx, target, button);
    };
    const Item *h = hit(m, ev.x, ev.y);
    switch (ev.act) {
    case Act::move:
        if (h && h->idx >= 0 && h->idx != idx) request(h->idx, 0);
        else if (h && h->idx == idx && req_.active && req_.final_button == 0) req_ = {};  // back on the current row: stop going elsewhere
        break;
    case Act::left:
        if (h && h->idx < 0) request(-1, h->btn);
        else if (h) request(h->idx, h->btn ? h->btn : kCross);
        else if (m.empty) request(-1, m.empty);
        break;
    case Act::right: request(-1, m.back); break;
    case Act::wheel_up: if (m.wheel_up) request(-1, m.wheel_up); break;
    case Act::wheel_down: if (m.wheel_down) request(-1, m.wheel_down); break;
    }
}

// shortcut: a new request replaces the one in progress (a fast wheel spin is one step per pulse), upgrade if that feels sluggish
std::uint16_t MenuMouse::step(const Menu &m, int idx, std::uint64_t frame) {
    if (pulse_) {
        const auto age = frame - pulse_at_;
        if (age < kHoldFields) return pulse_;
        if (age < kHoldFields + kReleaseFields) return 0;
        pulse_ = 0;
    }
    if (!req_.active) return 0;
    const auto pulse = [&](std::uint16_t b) {
        pulse_ = b;
        pulse_at_ = frame;
        if (log_on()) std::fprintf(stderr, "[menu-mouse] f=%llu pulse=%04x menu=%s idx=%d\n", static_cast<unsigned long long>(frame), b, m.name, idx);
        return b;
    };
    if (req_.target < 0 || idx == req_.target) {
        const auto b = req_.final_button;
        req_ = {};
        return b ? pulse(b) : 0;
    }
    if (req_.waiting) {
        if (idx != req_.from) req_.waiting = false;
        else if (frame - req_.at >= kDeadlineFields) req_ = {};
        if (req_.waiting || !req_.active) return 0;
    }
    // shortcut: writing the index jumps the logic but not the highlight (per-item state the game sets on input), so the pad walks there
    const Item *from = find_idx(m, idx), *to = find_idx(m, req_.target);
    if (!from || !to || ++req_.steps > kMaxSteps) {
        req_ = {};
        return 0;
    }
    req_.waiting = true;
    req_.from = idx;
    req_.at = frame;
    if (from->col == to->col) return pulse(to->row > from->row ? kDown : kUp);
    if (from->row < 0 && to->row >= 0) return pulse(kDown);  // left and right only go round the counters: step down into the grid first
    // the inventory's rows wrap round (12 columns): take the shorter way
    const int ahead = m.wrap ? (to->col - from->col + m.wrap) % m.wrap : 0;
    return pulse(m.wrap ? (ahead <= m.wrap / 2 ? kRight : kLeft) : to->col > from->col ? kRight : kLeft);
}

std::uint16_t MenuMouse::extra_buttons(std::uint16_t buttons, std::uint8_t left_y) {
    std::lock_guard lock(lock_);
    const auto frame = ps2::frames_run();
    feed_script(frame);
    int idx;
    const Menu *m = detect(idx);
    note(frame, m, idx);
    if (!m || buttons || std::abs(int(left_y) - 128) > 48) {  // no menu, or a real pad/keyboard input: give way
        req_ = {};
        pulse_ = 0;
        events_.clear();
        return 0;
    }
    if (req_.active && std::string(req_.menu->name) != m->name) req_ = {};
    for (const Event &ev : events_) handle(*m, idx, ev);
    events_.clear();
    return step(*m, idx, frame);
}

}  // namespace maximo
