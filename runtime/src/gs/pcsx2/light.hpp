// The ReX light (LUZ-RT2: ray traced shadows, lamps, bounced light, bloom, colour grading) and ambient occlusion for PCSX2's renderer. This side knows nothing of PCSX2:
// it is told what is drawn, keeps the scene's triangles and answers with the passes to run (GSDevice12::DoLight).
#pragma once
#include <cstdint>
#include <vector>

namespace ps2::gs::light {

struct Draw {  // GS registers as they stand for one of PCSX2's draws
    std::uint64_t prim, frame, zbuf, test, xyoffset;
    std::uint32_t tbp, tbw, tpsm;
    int sx0, sy0, sx1, sy1;          // scissor, inclusive
    int minx, miny, maxx, maxy;      // what the draw covers, inclusive, pixels of the picture
};
struct Corner { std::uint32_t x, y, z, a; };  // XYZ as in the register: 12.4 fixed point; the alpha of its colour

enum Program : std::uint32_t { kDepth, kTrace, kBlur, kBloom, kApply, kWater, kDof, kAoMain, kAoGtao, kAoBlur, kAoTemporal, kAoApply, kPrograms };
struct Pass { Program program; std::uint32_t x, y, record; };
struct Record { std::uint32_t v[64]; };
struct Job {
    std::uint32_t fbp, zbp;                       // blocks
    std::uint32_t width, height;                  // of the lit part in the renderer's own pixels, from the picture's corner
    std::uint32_t cells;                          // floats in one half-resolution plane
    std::vector<Record> records;                  // constant buffer b0, one per pass
    float light[384];                             // constant buffer b1
    std::vector<std::uint32_t> map;               // t2: the trees of triangles
    std::vector<Pass> passes;
};
inline constexpr std::uint32_t kPlanes = 23;

bool on();                                                   // the switch, as latched at the last vertical blank
void vblank(const void *pack, std::uint32_t bytes);          // what sample() wrote, on the drawing thread
std::uint32_t sample(std::uint8_t *out, std::uint32_t room);  // the camera and the level's lights, on the emulation thread at the vertical blank
bool before(const Draw &d, std::uint32_t scale, Job &job);   // before every draw. True: the scene is complete, light it now
void collect(const Draw &d, const Corner *corners, int triangles);  // three corners each
void nop(std::uint64_t value);                               // a write to the NOP register that carries a layer (ps2/luz.hpp)
bool is_mark(std::uint64_t value);
bool wanted(std::uint32_t program);                          // by the switches themselves, for building the programs when the renderer opens
bool smaa();                                                 // the anti-aliasing asked for is SMAA, not FXAA
void refused();                                              // the renderer in use cannot light: the game draws its own shadows again
void classic();                                              // a vertical blank with the classic renderer: the same

// How PCSX2's side reaches the functions above: its library also links alone (tests/pcsx2_alone.cpp). host/main.cpp fills it in.
struct Hooks {
    bool (*on)();
    bool (*before)(const Draw &, std::uint32_t, Job &);
    void (*collect)(const Draw &, const Corner *, int);
    void (*nop)(std::uint64_t);
    bool (*is_mark)(std::uint64_t);
    bool (*wanted)(std::uint32_t);
    bool (*smaa)();
    void (*refused)();
};
inline constexpr Hooks kHooks{on, before, collect, nop, is_mark, wanted, smaa, refused};
extern const Hooks *g_hooks;  // pcsx2/shim.cpp

}  // namespace ps2::gs::light
