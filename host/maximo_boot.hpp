#pragma once

#include <cstdint>

namespace ps2 {
struct Cpu;
}

namespace maximo::boot {

// The Maximo ReX boot (docs/maximo-rex/boot-moderno.md), on in every Maximo ReX build: no language screen, no 50/60 Hz screen,
// the language from rex-settings.ini (`language = ...`, written by the future launcher; English when absent), NTSC 60 Hz.
//
// SLES_517.59 PAL (ReverseEngineering/Boot/BOOT-IMPLEMENTACAO-02.md): MaximoMain (0x00139920) opens the
// language screen (0x00134FF0) and then the video mode screen (0x00134930). With the modern boot each screen is replaced by
// what its choice does in the original code: FontManager::SetLanguage(0x00345490, language) and Game_SetVideoMode(this, 2),
// the path of the "NTSC 60Hz" item. Both are tail calls: the guest function returns straight to MaximoMain.
//
// Called by the generated code at the entry of each screen (cmake/maximo-modern-boot.cmake). True means the screen was
// replaced: the generated function returns at once, as after its own `jr ra` (cpu.pc is the return address, or the real PC
// if the EE yielded inside the call). False runs the original screen.
bool language_screen(ps2::Cpu &cpu, std::uint32_t depth);
bool video_mode_screen(ps2::Cpu &cpu, std::uint32_t depth);

// Language codes of the game (the PS2 OSD codes): 1 English, 2 French, 3 Spanish, 4 German, 5 Italian. 0 for a word that is
// none of english/french/spanish/german/italian (or 1 to 5). portuguese is 3: the fan translation takes Spanish's place on its
// disc, and the launcher starts that disc for it.
int language_code(const char *word);

}  // namespace maximo::boot
