# 16:9 HUD anchored to the screen edges (SLES_517.59 PAL, ReverseEngineering/HUD/HUD-IMPLEMENTACAO-05.md): calls
# maximo::hud::anchor_point in Interface::Render (0x00146D00) at 0x00146F00, just before the HUD scene root is rendered, and at
# 0x00146F28, where the paths with and without that render meet again, and around the draw of the charged-ability ring
# (0x00147008 / 0x00147030, HUD-FIX-06); in a private copy of the generated unit. The hook does
# nothing unless the screen is 16:9 (host/maximo_hud.cpp). It calls no guest code, so the sites need not be entries.
set(maximo_hud_sites 00146F00 00146F28 00147008 00147030)

set(maximo_hud_unit "")
foreach(unit IN LISTS PS2_UNITS)
    file(STRINGS "${unit}" found REGEX "^L_00146D00:$" LIMIT_COUNT 1)
    if(found)
        set(maximo_hud_unit "${unit}")
        break()
    endif()
endforeach()
if(NOT maximo_hud_unit)
    message(FATAL_ERROR "The HUD anchor needs the generated Maximo PAL unit with Interface::Render (0x00146D00)")
endif()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${maximo_hud_unit}")
file(READ "${maximo_hud_unit}" maximo_hud_source)
string(REPLACE "\r\n" "\n" maximo_hud_source "${maximo_hud_source}")
foreach(site IN LISTS maximo_hud_sites)
    string(FIND "${maximo_hud_source}" "\nL_${site}:\n" at)
    string(FIND "${maximo_hud_source}" "\nL_${site}:\n" last REVERSE)
    if(at EQUAL -1 OR NOT at EQUAL last)
        message(FATAL_ERROR "Unexpected generated code: no single label L_${site} for the HUD anchor")
    endif()
    string(REPLACE "\nL_${site}:\n" "\nL_${site}:\n    maximo::hud::anchor_point(c, depth, 0x${site}u);\n"
        maximo_hud_source "${maximo_hud_source}")
endforeach()
get_filename_component(maximo_hud_name "${maximo_hud_unit}" NAME)
set(maximo_hud_generated "${CMAKE_CURRENT_BINARY_DIR}/maximo-hud-anchor/${maximo_hud_name}")
file(CONFIGURE OUTPUT "${maximo_hud_generated}" CONTENT "#include \"maximo_hud.hpp\"\n${maximo_hud_source}" @ONLY)
list(REMOVE_ITEM PS2_UNITS "${maximo_hud_unit}")
list(APPEND PS2_UNITS "${maximo_hud_generated}")
