#pragma once

#include <cstdint>

namespace ps2 {
struct Cpu;
}

namespace maximo::camera {

// True when the modern camera is on: PS2_CAMERA=modern|classic wins over camera_mode in rex-settings.ini (set live by the F1 window);
// without a window it is classic unless PS2_CAMERA=modern. Cheap enough to call every frame.
bool modern();

// Called by the generated code of the camera (cmake/maximo-camera.cmake, SLES_517.59 PAL, ReverseEngineering/Controle/CAMERA-03-NATIVA.md)
// at the labels listed in kHookSites (host/maximo_camera.cpp). `site` is the label address. The native camera already turns with the
// right stick X, reorients on L1 and has the R3 head camera; what the hook adds, only when modern() is true, is the third person pitch:
// accumulated from the right stick Y (CameraFollow+428) or, in both modes, from the mouse, and applied to the eye (modern) or to the view matrix just before
// Camera::SetViewMatrix (classic), and the walls: the modern eye comes closer to Maximo instead of stopping, so it turns every way next to
// a wall (orbit_in / orbit_out). Classic mode without a mouse: the game is unchanged. Only the modern camera calls guest code (the game's ray test).
void hook(ps2::Cpu &c, std::uint32_t depth, std::uint32_t site);

// Direct mouse look: mouse_motion() takes relative pixels from the window thread; the hook turns them into yaw and pitch once per frame
// (no stick, no cap). A headless run takes PS2_CAMERA_MOUSE_SCRIPT="start:count:dx:dy;...": dx,dy pixels per frame for count frames.
void mouse_motion(int dx, int dy);
void set_mouse_sensitivity(int percent);
// Share of the way from a to b that no wall of the level is in (1: all of it), by the game's own ray test.
float way_open(ps2::Cpu &c, std::uint32_t depth, const float (&a)[3], const float (&b)[3]);

// How far below a place the ground is, by the same ray test; -1: none down to `most`.
float fall(ps2::Cpu &c, std::uint32_t depth, const float (&from)[3], float most);

bool first_person();  // the game's head camera (R3) is on

// LUZ-01: called at 0x001D9E08 (PShadowBuffer::Render, one shadow volume per pass of its loop). True when the dynamic light is drawing
// and `volume` is the player's, so the caller skips the original round shadow. Reads only.
bool skip_player_shadow(std::uint32_t volume);

// LUZ-RT2 round 4: called at the start and the end of MaxEngine::RenderWorld (0x00132070, 0x001320FC) and RenderSkybox (0x00132120,
// 0x00132278). Notes the stretch of the display list each one wrote (ps2::luz::mark_layer). Reads only.
void note_layer(std::uint32_t site, std::uint32_t engine);  // engine: r4, the MaxEngine at the start sites

// LUZ-RT2 round 5: called in PWorld::Render once a cut scene's view and projection are built (0x0019CAD0). Hands them to the light. Reads only.
void note_cut_camera(std::uint32_t sp);

// Drops the accumulated pitch.
void reset();

}  // namespace maximo::camera
