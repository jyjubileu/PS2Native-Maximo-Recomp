// A code window whose image the game replaces: the translation of the old image must not serve calls into the new one (dispatch.cpp).
#include "ps2/generated.hpp"
#include "ps2/system.hpp"

#include <cstdio>

#define CHECK(x) do { if (!(x)) { std::printf("FAILED line %d: %s\n", __LINE__, #x); return 1; } } while (0)

namespace {
constexpr std::uint32_t kBase = 0x00514000u, kWords = 1024;
std::uint32_t g_checks[2 * kWords];
std::uint16_t g_entries[kWords];
void unit(ps2::Cpu &, std::uint32_t, std::uint32_t) {}
}  // namespace

int main() {
    g_entries[0] = 1;
    for (std::uint32_t k = 0; k < kWords; ++k) {
        g_checks[2 * k] = 4 * k, g_checks[2 * k + 1] = 0x24000000u + k;
        ps2::st32(kBase + 4 * k, 0x24000000u + k);
    }
    const ps2::UnitInfo units[] = {{0, 4 * kWords, unit, g_entries}};
    const ps2::ModuleInfo module{"old", kBase, 4 * kWords, g_checks, kWords, units, 1};
    ps2::register_modules(&module, 1);
    CHECK(ps2::has_code(kBase));
    ps2::st32(kBase + 4 * (kWords - 1), 0);  // the next level's overlay: one word differs, far from where the turning check is
    ps2::code_may_have_changed();
    CHECK(!ps2::has_code(kBase));
    ps2::st32(kBase + 4 * (kWords - 1), 0x24000000u + kWords - 1);
    CHECK(ps2::has_code(kBase));  // the old overlay is back
    std::printf("ps2codewindowtest PASS\n");
}
