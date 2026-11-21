#include "settings.hpp"

#include "ps2/os.hpp"

#include <algorithm>
#include <charconv>
#include <cstdio>
#include <sstream>
#include <string_view>

namespace rexsettings {
namespace {

constexpr const char *kRenderers[] = {"auto", "dx12", "vulkan", "cpu"};
constexpr const char *kSync[] = {"auto", "fifo", "immediate"};

std::string_view trim(std::string_view s) {
    const auto a = s.find_first_not_of(" \t\r");
    if (a == s.npos) return {};
    return s.substr(a, s.find_last_not_of(" \t\r") - a + 1);
}

bool number(std::string_view s, int min, int max, int &out) {
    if (s.empty()) return false;
    int value = 0;
    const auto [end, error] = std::from_chars(s.data(), s.data() + s.size(), value);
    if (error != std::errc{} || end != s.data() + s.size() || value < min || value > max) return false;
    out = value;
    return true;
}

bool flag(std::string_view s, bool &out) {
    if (s != "on" && s != "off") return false;
    out = s == "on";
    return true;
}

template <class E, std::size_t N>
bool option(std::string_view s, const char *const (&words)[N], E &out) {
    for (std::size_t i = 0; i < N; ++i) {
        if (s != words[i]) continue;
        out = static_cast<E>(i);
        return true;
    }
    return false;
}

bool read_option(Preferences &p, std::string_view key, std::string_view value) {
    if (key == "renderer") return option(value, kRenderers, p.renderer);
    if (key == "sync") return option(value, kSync, p.sync);
    if (key == "scale") return number(value, 0, 4, p.scale);
    if (key == "sharp_2d") return number(value, -1, 2, p.sharp_2d);
    if (key == "look") return number(value, -1, 5, p.look);
    if (key == "fullscreen") return flag(value, p.fullscreen);
    if (key == "fps") return flag(value, p.fps);
    return false;
}

}  // namespace

const char *renderer_word(Renderer renderer) { return kRenderers[static_cast<int>(renderer)]; }
const char *sync_word(Sync sync) { return kSync[static_cast<int>(sync)]; }

Preferences load(const std::string &path) {
    Preferences preferences;
    std::FILE *file = ps2::os::open(path, "rb");
    if (!file) return preferences;
    std::string text;
    char buffer[4096];
    for (std::size_t n; (n = std::fread(buffer, 1, sizeof buffer, file)) > 0;) {
        text.append(buffer, n);
        if (text.size() > 64 * 1024) break;
    }
    const bool failed = std::ferror(file) != 0 || text.size() > 64 * 1024;
    std::fclose(file);
    if (failed) {
        std::fprintf(stderr, "[settings] cannot read %s; using defaults\n", path.c_str());
        return preferences;
    }
    if (text.starts_with("\xef\xbb\xbf")) text.erase(0, 3);
    std::istringstream lines(text);
    int line_number = 0;
    for (std::string line; std::getline(lines, line);) {
        ++line_number;
        const auto content = trim(std::string_view(line).substr(0, line.find('#')));
        if (content.empty()) continue;
        const auto delimiter = content.find('=');
        if (delimiter == content.npos || !read_option(preferences, trim(content.substr(0, delimiter)), trim(content.substr(delimiter + 1))))
            std::fprintf(stderr, "[settings] %s:%d: ignored invalid setting\n", path.c_str(), line_number);
    }
    std::fprintf(stderr, "[settings] loaded %s\n", path.c_str());
    return preferences;
}

bool save(const std::string &path, const Preferences &p, std::string &why) {
    if (path.empty()) {
        why = "settings path is empty";
        return false;
    }
    ps2::os::FileLock lock;
    bool busy = false;
    if (!lock.take(path + ".lock", busy, why)) {
        if (busy) why = "settings are being saved by another process";
        return false;
    }
    std::ostringstream out;
    out << "# Maximo Rex Settings\n"
        << "renderer = " << renderer_word(p.renderer) << '\n'
        << "sync = " << sync_word(p.sync) << '\n'
        << "scale = " << p.scale << '\n'
        << "sharp_2d = " << p.sharp_2d << '\n'
        << "look = " << p.look << '\n'
        << "fullscreen = " << (p.fullscreen ? "on" : "off") << '\n'
        << "fps = " << (p.fps ? "on" : "off") << '\n';
    const auto text = out.str();
    return ps2::os::replace_file(path, text.data(), text.size(), &why);
}

}  // namespace rexsettings
