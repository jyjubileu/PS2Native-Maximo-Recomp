#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

namespace ps2 {
struct Cpu;
}

// The Debug Menu, a mod of the F1 menu (tab "Mods"): what the game (SLES_517.59 PAL) is doing, a log of slow frames and events, and
// commands to prepare a test. Off by default: then nothing here reads or changes the game.
namespace maximo::debug {

inline std::atomic<bool> g_on{false}, g_god{false};
enum Section : unsigned { kSpeed = 1, kGame = 2, kInput = 4, kEvents = 8, kSystem = 16, kAtFirst = 15 };  // kEvents: the log, the rest is on the panel
inline std::atomic<unsigned> g_sections{kAtFirst};

// The tab "World" (maximo_debug_world.cpp).
inline std::atomic<bool> g_frozen{false}, g_fly{false}, g_fly_locked{false}, g_enemies_held{false};
inline std::atomic<int> g_slow{1};  // one frame of the game in this many
enum Show : unsigned { kShowWalls = 1, kShowHits = 2, kShowAreas = 4, kShowEnemies = 8, kShowReach = 16, kShowFrame = 32 };
inline std::atomic<unsigned> g_show{0};

constexpr int kLevels = 21;
// The player's numbers that can be set, in the order of the rows in F1.
enum Item { life, lives, koins, spirits, keys, power, kItems };

struct Snapshot {
    bool player = false;   // the player exists and a level is running
    bool running = false;  // ... and not paused
    bool scene = false;  // a cut scene of the level is on: neither player nor running
    int level = -1, state = 0, action = 0, weapon = -1;
    bool all_items = false;  // what the shops sell for good: weapons, blows, shield, auras, boxers, strength and power
    unsigned weapons = 0;  // the ones the player has, by bit
    int armour = 0, shield = 0;
    std::array<int, kItems> items{};
    std::array<float, 3> place{}, checkpoint{};
    float facing = 0;
};
Snapshot now();
std::string level_name(int level);  // the game's own name for it

// What window.cpp gave to controller port 1 last: the sticks as SDL reads them (-32768 to 32767) and as the game gets them (0 to 255).
struct Pad {
    std::string held;  // the names of the PS2 buttons that are down
    std::array<int, 4> raw{};
    std::array<int, 4> sent{128, 128, 128, 128};
    std::string device;
    int deadzone = 0;
};
void pad(const Pad &from);
void load(const std::string &text);  // the processor's and the graphics card's share of the last second
void system(const std::vector<std::string> &lines);  // the build, the renderer and the window, for the panel
enum class Topic { all, level, player, speed, created, error, kTopics };
void note(const std::string &event, Topic topic = Topic::level);  // to the log: the screen's last events, the console and reports\debug.txt, at once
std::vector<std::string> events(Topic topic, std::size_t most);  // the last ones, oldest first

// Requests from F1. They are carried out in the player's next update; a paused game is taken out of the pause for them.
void set_item(Item item, int value);
int wanted(Item item);  // the value on its way, or the present one
void unlock_weapons();
void unlock_items();
void restart_checkpoint();
void go_to_level(int level);
void keep_place();
bool can_return();
void return_to_place();
void reset();  // everything back to how the mod starts, but for its own switch
bool waiting();
void leave_pause();    // for a request that is not one of these: the weapon
bool presses_start();  // START has to be down on port 1 now, to leave the pause

void step();     // one frame of the frozen game
void let_run();  // the same, for something that needs the game to go on
bool flying();   // the free camera has the controls
void turn_stick(std::uint8_t &x, std::uint8_t &y);  // with the free camera locked: the left stick, from what the picture shows to what the game's own camera sees
void fly_mouse(float dx, float dy);
void fly_pad(int lx, int ly, int rx, int ry, bool up, bool down, bool fast);
// The tab "Create" (maximo_debug_spawn.cpp): enemies and people made in front of the player, and the player's appearance.
enum class Group { all, enemy, boss, person, here, kGroups };
enum class Where { ahead, kept, camera, kWheres };
struct KindView {
    const char *name;
    int type;
    Group group;
    int variants;
    bool here;        // this variant can be made in this level
    std::string why;  // ... or why not
};
int kind_count();
KindView kind_view(int kind, int variant);
void create(int kind, int variant, int count, Where where, bool faces, bool parked);
bool creating();
std::vector<std::string> created();
void remove_created(int which);  // -1: all of them
constexpr int kSkins = 4;        // the fifth form of Player::SetMaximo is the transformation, which is more than a look
int skin();                      // -1: the game's
void set_skin(int form);
std::array<float, 3> kept_place();
std::array<float, 3> camera_place();
std::array<float, 3> camera_look();  // the way it points, of length 1
struct Call { std::uint32_t function, a1 = 0, a2 = 0, a3 = 0, a0 = 0, a4 = 0; float f12 = 0, f13 = 0; };  // a0 = 0: the player; what follows a4 is 0
constexpr std::uint32_t kRecord = 160;  // bytes for a call to work with, on the game's stack
bool spawn_call(Call &call, std::uint32_t result, std::uint32_t record, const Snapshot &s, bool first);  // the next call, after `result` of the last one
void spawn_frame(const Snapshot &s);
bool parked(std::uint32_t entity);
void reset_spawn();
std::string spawn_changes();
bool reach_of(std::uint32_t entity, std::array<std::array<float, 4>, 2> &balls);  // where it notices the player and where it attacks: centre and radius

void reset_world();
void back_to_normal_time();  // before another level: neither frozen nor with the free camera
void world_frame(bool playing);
std::string world_changes();
struct Scene {  // over the picture: -1 to 1 from its left to its right and from its top to its bottom
    struct Line { float x0, y0, x1, y1; std::uint32_t color; };
    struct Label { float x, y; std::string text; };
    std::vector<Line> lines;
    std::vector<Label> labels;
    int awake = 0, asleep = 0;  // enemies
};
Scene scene();

void frame();       // end of a frame, on the emulation thread
void skip_frame();  // F1 closed: the time it was open is not a slow frame

struct Panel {
    std::vector<std::string> lines;  // one that starts with '!' is a warning
    std::vector<float> ms;           // the last frames, oldest first
    float target = 0;                // the time a frame should take
};
Panel panel(const std::string &active);  // `active`: the changes that window.cpp made itself
std::string report(const std::string &settings);

// Calls from the generated code (cmake/maximo-options.cmake).
bool player_point(ps2::Cpu &cpu, std::uint32_t depth);  // entry of Player::Execute: carries out a request
void skin_point(ps2::Cpu &cpu);                         // entry of Player::SetMaximo
bool life_point(ps2::Cpu &cpu);                         // entry of Player::GameVarSub: true when the hit does not count
bool level_point(ps2::Cpu &cpu);                        // main loop, after a level: true when it goes on to the chosen one
bool held_time(ps2::Cpu &cpu);       // main loop, the pause has been read: true when the world stands still this frame
bool held_frame(ps2::Cpu &cpu);      // ... the camera has moved: true to draw as the pause does
void held_hud(ps2::Cpu &cpu);        // ... but for the HUD
bool enemy_turn(ps2::Cpu &cpu);      // ExecuteApparitions, one of them: true to pass it over
bool enemy_moves(ps2::Cpu &cpu);     // entry of EntityBaseClass::ProcessPhysics: true when it stays where it is
void enemy_animates(ps2::Cpu &cpu);  // entry of EntityBaseClass::Animate
void camera_in(ps2::Cpu &cpu);       // entry of Camera::Update
void camera_out(ps2::Cpu &cpu);      // ... its view matrix is made and not used yet
void cut_camera_in(ps2::Cpu &cpu);   // PWorld::Render in a cut scene, before its view is made from the scene's camera
void cut_camera_out();               // ... and once it is made: the scene goes on from its own

}  // namespace maximo::debug
