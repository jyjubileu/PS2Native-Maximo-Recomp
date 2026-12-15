#pragma once

namespace rexsettings {
enum class MenuAspect;  // host/settings.hpp, which needs SDL.h that the game library lacks
}

namespace maximo {

// The title menus and the inventory of a 16:9 game are shown 4:3 (menu_aspect = pillarbox|art): the same shape switch as F1's "Proporção".
bool menu_wants_43();  // PAL menus only: the title menu (no level loaded) or the inventory, with a settled mode
void menu_aspect_set(rexsettings::MenuAspect a);  // PS2_MENU_ASPECT=stretch|pillarbox|art wins over the ini
void menu_aspect_vblank();  // emulation thread, once per vblank; works without a window
bool menu_aspect_forced();  // the shape is 4:3 because of a menu, not by the player's choice
bool menu_aspect_is_art();  // the effective choice is "art" (env or ini), forced or not
bool menu_aspect_art();  // art is chosen and a menu has the game in 4:3 now: the window shows the picture behind it
void menu_aspect_user_choice();  // the player chose a shape in F1: the forced switch ends

}  // namespace maximo
