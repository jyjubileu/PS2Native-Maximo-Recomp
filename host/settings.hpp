#pragma once

#include <string>

namespace rexsettings {

enum class Renderer { automatic, d3d12, vulkan, cpu };
enum class Sync { automatic, fifo, immediate };

struct Preferences {
    Renderer renderer = Renderer::automatic;
    Sync sync = Sync::automatic;
    int scale = 0;      // 0 uses the value from keys.ini, then the runtime default.
    int sharp_2d = -1;  // -1 uses the value from keys.ini.
    int look = -1;
    bool fullscreen = false;
    bool fps = false;
};

Preferences load(const std::string &path);
bool save(const std::string &path, const Preferences &preferences, std::string &why);
const char *renderer_word(Renderer renderer);
const char *sync_word(Sync sync);

}  // namespace rexsettings
