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
// accumulated from the right stick Y (CameraFollow+428) and applied to the view matrix (CameraFollow+96) just before it goes to
// Camera::SetViewMatrix. Classic mode: returns at once, the game is unchanged. No guest code is called.
void hook(ps2::Cpu &c, std::uint32_t depth, std::uint32_t site);

// Direct mouse look: mouse_motion() takes relative pixels from the window thread; the hook turns them into yaw and pitch once per frame
// (no stick, no cap). A headless run takes PS2_CAMERA_MOUSE_SCRIPT="start:count:dx:dy;...": dx,dy pixels per frame for count frames.
void mouse_motion(int dx, int dy);

// Drops the accumulated pitch.
void reset();

}  // namespace maximo::camera
