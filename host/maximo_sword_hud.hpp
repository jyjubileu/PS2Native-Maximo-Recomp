// The HUD in the shape of Maximo's sword (F1, tab "Mods"): the emblem is the pommel, the life runs in the groove of the blade and the power under it.
// It takes the look of the sword's enchantment. The game's own bars and emblem go out of the screen meanwhile (maximo_hud.cpp).
#pragma once
#include "quickmenu.hpp"

#include <atomic>
#include <cstdint>
#include <mutex>

namespace maximo::swordhud {

struct Now {
    bool shown = false;
    int life = 0;     // 200 for each part of the green bar
    int blocks = 0;   // how many of them the player has, up to 9
    int power = 0;    // 640 for each part of the red bar
    int parts = 0;    // how many of them the player has, up to 9
    int charge = 0;   // of the ability: 40 closes the ring
    int element = 0;  // sword::Element
    int units = 0;    // of the enchantment, 20 at most
    int step = 0;     // of what burns: stands still while the game is paused
    int fade = 0;     // of the game's screen, 255: nothing but its colour is seen
    std::uint32_t fade_colour = 0;  // red in the low byte
    bool operator==(const Now &) const = default;
};

inline std::atomic<bool> g_on{false};
inline std::atomic<bool> g_ready{false};  // its pictures are there: only then do the game's own bars go
inline std::mutex g_mutex;                // the two below, from the emulation thread to the window's
inline Now g_now;
inline std::uint64_t g_frame = 0;         // when g_now was read
inline bool replaces() { return g_on.load(std::memory_order_relaxed) && g_ready.load(std::memory_order_relaxed); }

// On the window thread.
bool due(int window_width, int window_height, bool wide, int percent);  // it has to be painted again; reads the pictures at the size they need
bool showing();
void paint(int window_width, int window_height, bool wide, int percent, quickmenu::Picture &panel);  // under what `panel` holds already

}  // namespace maximo::swordhud
