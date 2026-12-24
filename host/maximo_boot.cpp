#include "maximo_boot.hpp"

#include "ps2/cpu.hpp"
#include "ps2/generated.hpp"
#include "ps2/memory.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace maximo::boot {
namespace {

// SLES_517.59 PAL (ReverseEngineering/Boot/BOOT-IDIOMA-01.md, ReverseEngineering/Video/VIDEO-60HZ-01.md).
constexpr std::uint32_t kFontManager = 0x00345490;  // gInterface + 0x80
constexpr std::uint32_t kSetLanguage = 0x00134790;  // FontManager::SetLanguage(this, code): byte this+0x13, LanguageTable
constexpr std::uint32_t kSetVideoMode = 0x00135980; // Game_SetVideoMode(this, mode): 3 PAL 50 Hz, anything else NTSC 60 Hz
constexpr std::uint32_t kModeNtsc60 = 2;            // what the "NTSC 60Hz" item passes
constexpr int kDefaultLanguage = 1;                 // English

// Diagnostics only, not a player option: PS2_MAXIMO_MODERN_BOOT=0 brings the original screens back (to compare with the
// original boot in the same build).
bool enabled() {
    static const bool on = [] {
        const char *v = std::getenv("PS2_MAXIMO_MODERN_BOOT");
        return !(v && v[0] == '0');
    }();
    return on;
}

// PS2_MAXIMO_LANGUAGE: a word or a code (the runner sets it from `language = ...` in rex-settings.ini when it is not given).
int chosen_language() {
    const char *v = std::getenv("PS2_MAXIMO_LANGUAGE");
    if (!v || !*v) return kDefaultLanguage;
    const int code = language_code(v);
    if (code) return code;
    std::fprintf(stderr, "[boot] PS2_MAXIMO_LANGUAGE=%s is not english, french, spanish, german, italian, portuguese or 1 to 5: English\n", v);
    return kDefaultLanguage;
}

void set_reg(ps2::Cpu &cpu, int r, std::uint32_t value) {
    cpu.r[r].d[0] = static_cast<std::uint64_t>(static_cast<std::int64_t>(static_cast<std::int32_t>(value)));
}

// The screen's caller already set ra to its return address; the replacement returns there by itself.
bool tail_call(ps2::Cpu &cpu, std::uint32_t depth, std::uint32_t target) {
    ps2::call(cpu, target, depth);
    return true;
}

}  // namespace

int language_code(const char *word) {
    static constexpr const char *kWords[] = {"english", "french", "spanish", "german", "italian"};
    for (int i = 0; i < 5; ++i)
        if (std::strcmp(word, kWords[i]) == 0) return i + 1;
    if (std::strcmp(word, "portuguese") == 0) return 3;
    if (word[0] >= '1' && word[0] <= '5' && word[1] == 0) return word[0] - '0';
    return 0;
}

bool language_screen(ps2::Cpu &cpu, std::uint32_t depth) {
    if (!enabled()) return false;
    const int language = chosen_language();
    std::fprintf(stderr, "[boot] language screen skipped: SetLanguage(%d)\n", language);
    set_reg(cpu, 4, kFontManager);
    set_reg(cpu, 5, static_cast<std::uint32_t>(language));
    return tail_call(cpu, depth, kSetLanguage);
}

bool video_mode_screen(ps2::Cpu &cpu, std::uint32_t depth) {
    if (!enabled()) return false;
    std::fprintf(stderr, "[boot] video mode screen skipped: SetVideoMode(%08x, NTSC 60 Hz)\n", cpu.r[4].w[0]);
    set_reg(cpu, 5, kModeNtsc60);  // a0 is the screen's own argument, the object the menu passes too
    return tail_call(cpu, depth, kSetVideoMode);
}

}  // namespace maximo::boot
