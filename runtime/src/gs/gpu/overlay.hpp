#pragma once

// A picture laid over the game's picture in the window: the quick menu of the native runner (host/quickmenu.cpp). It is drawn in the
// present pass only, after the game's picture, so the game, the pictures it saves (--frames-dir, F9) and its save states never contain it.
// Called on the thread that presents (the window thread in a run with threads, the emulation thread in a run with one).

#include <cstdint>
#include <string>

namespace ps2::gs::gpu {

// rgba: straight alpha, red in the low byte, `width` x `height`, its top left corner at x, y in window pixels. nullptr takes it away.
void set_overlay(const std::uint32_t *rgba, std::uint32_t width, std::uint32_t height, std::uint32_t x, std::uint32_t y);
// The PNG shown over the whole window behind a menu forced to 4:3 (kVideoMenuArt). False (and a log line) when it is missing, does not
// open or is too big; the bars stay black. Calling it again replaces the picture; the GPU objects are made at the next present.
bool set_menu_art(const std::string &png_path);
// The last picture of the game once more, with the picture look of now and the overlay: for a game that waits (the menu is open) and
// sends no new pictures. False when there is no window surface or no picture yet.
bool present_again();
// The internal resolution of the running game (gpu.hpp). set_scale may run on another thread while the drawing one waits; show_last then
// shows the last picture out of the new memory.
bool can_set_scale();
bool set_scale(std::uint32_t scale, std::uint32_t aniso);
void show_last();

const char *active_renderer();  // Actual GS backend, including software fallback.
const char *active_present_mode();  // nullptr when no WebGPU surface is attached.
bool supports_immediate_present();
bool supports_motion_fields();
bool supports_dual_motion_fields();

}  // namespace ps2::gs::gpu
