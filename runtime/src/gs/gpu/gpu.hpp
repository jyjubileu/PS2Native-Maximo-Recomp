#pragma once

#include "../gs.hpp"
#include "../luz_map.hpp"

#include <cstdint>
#include <vector>

namespace ps2::gs::gpu {

enum class Mode { off, mirror, primary };

struct DisplaySource {
    std::uint32_t fbp, fbw, psm, dbx, dby, width, height;
    bool halved;
    DisplayOverlay overlay;
};

struct SurfaceTarget {
    enum Kind { X11, Wayland, Canvas, Win32, Metal } kind;
    void *display;
    std::uint64_t window;
    void *surface;
    const char *selector;
    std::uint32_t width, height;
};

extern Mode g_current_mode;  // set by init(); read through mode() on every shape, so it is not a call
inline Mode mode() { return g_current_mode; }
// PS2_TEX_OVERRIDES with a PCSX2-style pack (texrep.hpp): gs.cpp then keeps the CPU copy of graphics memory and of the palette up to date although the GPU draws
// (feed_image, load_clut, local_copy) and tells texrep about every other write. False (the usual): none of that runs.
extern bool g_tex_shadow;
inline bool tex_shadow() { return g_tex_shadow; }
bool init(Mode m);
void draw(const State &s, const Vertex *v, int count);
void image_begin(const State &s);
void image_data(const std::uint8_t *data, std::size_t bytes);
void local_copy(const State &s);
void load_clut(std::uint64_t tex0, std::uint64_t texclut);
void flush();
// REX-LIGHTING-05: the game camera's projection as read at the last vblank (fx, fy, centre x, centre y, Z offset, Z constant), in
// order with the drawing; ReX Lighting uses it once it is plausible and stable, the older fixed model otherwise.
// REX-LIGHTING-10 adds the pose (R by columns at 0x313800/10/20, t at 0x313830, the eye at 0x313840: 15 floats after the six).
inline constexpr int kCameraValues = 21;
void camera(const float values[kCameraValues]);
// LUZ-01: the stage's lights as read at the last vblank (luz_map.hpp).
void lights(const luz::MapLights &l);
void texflush();
void wait_idle();
void download(std::uint8_t *memory, std::uint32_t offset = 0, std::uint32_t bytes = kMemorySize);
bool download_async(std::uint8_t *memory, std::uint32_t offset, std::uint32_t bytes, std::uint32_t serial);
bool finish_download(std::uint32_t serial);
// The depth round trip: trip_save copies graphics memory offset..offset+bytes (every sample) into one of
// kTripSlots copies, trip_restore puts it back in place of the upload under way (false, and nothing done, unless that upload has had
// no data yet), trip_read gives the copy's bytes as a download would have. trip_supported: the compute path only, not PS2_GPU_HW.
inline constexpr std::uint32_t kTripSlots = 4;
bool trip_supported();
void trip_save(std::uint32_t slot, std::uint32_t offset, std::uint32_t bytes);
bool trip_restore(std::uint32_t slot, std::uint32_t offset, std::uint32_t bytes);
void trip_read(std::uint32_t slot, std::uint32_t bytes, std::uint8_t *out);
void read_state(std::vector<std::uint32_t> &vram, std::uint32_t &scale, std::vector<std::uint32_t> &clut);
void write_state(const std::vector<std::uint32_t> &vram, std::uint32_t scale, const std::vector<std::uint32_t> &clut);
void reset_display_history();
// The internal resolution (1 to 4) and the anisotropic filtering (1 = off, 2, 4, 8 or 16) of a running game, on the thread that draws; takes seconds (the programs are built again). False: it stays as it was.
bool set_scale(std::uint32_t scale, std::uint32_t aniso);
bool display(const DisplaySource &src, std::vector<std::uint32_t> &rgba, std::uint32_t &width, std::uint32_t &height);
bool display_async(const DisplaySource &src, std::vector<std::uint32_t> &rgba, std::uint32_t &width, std::uint32_t &height);
bool attach_surface(const SurfaceTarget &target);
void resize_surface(std::uint32_t width, std::uint32_t height);
bool has_surface();
bool present(const DisplaySource &src, const DisplayRegs &regs);
double busy_ms();
void stats();

}
