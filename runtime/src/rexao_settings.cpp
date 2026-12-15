// ReX Lighting settings (REX-LIGHTING-01): the host writes them, the renderer reads them once per frame.
#include "ps2/rexao.hpp"

#include <algorithm>
#include <cstdlib>
#include <mutex>
#include <string>

namespace ps2::rexao {
namespace {
// The starting value comes from the environment, so a run without the window (validate.py: --frames, no host settings) can
// test the effect too: REX_AO=0|1, REX_AO_DEBUG=0|depth|ao, REX_AO_QUALITY=low|medium|high, REX_AO_INTENSITY and REX_AO_RADIUS
// in percent. With the window, the host replaces it from rex-settings.ini (where the same REX_AO and REX_AO_DEBUG still win).
Settings from_env() {
    Settings s;
    const auto env = [](const char *name) -> std::string {
        const char *v = std::getenv(name);
        return v ? std::string(v) : std::string();
    };
    const auto number = [](const std::string &v, int fallback) {
        char *end = nullptr;
        const long n = std::strtol(v.c_str(), &end, 10);
        return !v.empty() && end && *end == '\0' ? static_cast<int>(n) : fallback;
    };
    if (const std::string v = env("REX_AO"); !v.empty()) s.mode = v == "gtao" ? Mode::gtao : v != "0" ? Mode::ssao : Mode::off;
    if (const std::string v = env("REX_AO_DEBUG"); !v.empty()) s.debug = v == "depth" ? Debug::depth : v == "ao" ? Debug::ao : Debug::none;
    if (const std::string v = env("REX_AO_QUALITY"); !v.empty()) s.quality = v == "low" ? Quality::low : v == "high" ? Quality::high : Quality::medium;
    s.temporal = env("REX_AO_TEMPORAL") == "1";
    s.intensity = number(env("REX_AO_INTENSITY"), s.intensity);
    s.radius = number(env("REX_AO_RADIUS"), s.radius);
    return clamp(s);
}
std::mutex g_lock;
Settings g_settings = from_env();
}  // namespace

Settings clamp(Settings s) {
    if (s.mode != Mode::off && s.mode != Mode::ssao && s.mode != Mode::gtao) s.mode = Mode::off;
    if (static_cast<int>(s.quality) > static_cast<int>(Quality::high)) s.quality = Quality::medium;
    if (static_cast<int>(s.debug) > static_cast<int>(Debug::ao)) s.debug = Debug::none;
    s.intensity = std::clamp(s.intensity, kIntensityMin, kIntensityMax);
    s.radius = std::clamp(s.radius, kRadiusMin, kRadiusMax);
    return s;
}

void set(const Settings &s) {
    const Settings c = clamp(s);
    std::lock_guard<std::mutex> hold(g_lock);
    g_settings = c;
}

Settings get() {
    std::lock_guard<std::mutex> hold(g_lock);
    return g_settings;
}

}  // namespace ps2::rexao
