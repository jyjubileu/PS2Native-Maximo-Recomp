# Modern camera (SLES_517.59 PAL, ReverseEngineering/Controle/CAMERA-03-NATIVA.md): calls maximo::camera::hook at labels of the
# CameraFollow code (UpdateCameraPos 0x00177BB0/0x00177C34/0x001780B8, its head camera branch 0x00177BF8, view matrix 0x0017831C, L1 check 0x00178D4C, Init/Reset 0x001793C0/0x00179600) and of
# CameraCutManager::StartCutCamera (0x0017C700), in private copies of the generated units. The hook does nothing unless the modern camera
# is on (host/maximo_camera.cpp). Only 0x001780B8 calls guest code (the ray test, start to end, every register put back), so the sites need not be entries. The units are looked up by label in PS2_UNITS,
# so a unit that another maximo-*.cmake already replaced is chained on its copy.
# 0x001D9E08 (PShadowBuffer::Render) is not a camera site: LUZ-01 jumps over the player's round shadow to 0x001D9E24 there.
set(maximo_camera_sites 00178B30 00178FB4 00178D0C 00178D74 00178D84 00177BB0 00177C34 001780B8 00177BF8 0017831C 00178D4C 001793C0 00179600 0017C700 001D9E08 00132070 001320FC 00132120 00132278 0019CAD0 0019C8D0 00165F14 00165F1C 00133950)

foreach(site IN LISTS maximo_camera_sites)
    set(maximo_camera_unit "")
    foreach(unit IN LISTS PS2_UNITS)
        file(STRINGS "${unit}" found REGEX "^L_${site}:$" LIMIT_COUNT 1)
        if(found)
            set(maximo_camera_unit "${unit}")
            break()
        endif()
    endforeach()
    if(NOT maximo_camera_unit)
        message(FATAL_ERROR "The modern camera needs the generated Maximo PAL unit with the label L_${site}")
    endif()
    file(READ "${maximo_camera_unit}" maximo_camera_source)
    string(REPLACE "\r\n" "\n" maximo_camera_source "${maximo_camera_source}")
    string(FIND "${maximo_camera_source}" "\nL_${site}:\n" at)
    string(FIND "${maximo_camera_source}" "\nL_${site}:\n" last REVERSE)
    if(at EQUAL -1 OR NOT at EQUAL last)
        message(FATAL_ERROR "Unexpected generated code: no single label L_${site} for the modern camera")
    endif()
    set(maximo_camera_call "maximo::camera::hook(c, depth, 0x${site}u);")
    if(site STREQUAL "001D9E08")
        if(NOT maximo_camera_source MATCHES "\nL_001D9E24:\n")
            message(FATAL_ERROR "Unexpected generated code: no label L_001D9E24 next to L_001D9E08")
        endif()
        set(maximo_camera_call "if (maximo::camera::skip_player_shadow(c.r[4].w[0])) goto L_001D9E24;")
    endif()
    if(site MATCHES "^00132|^0019C8D0")  # MaxEngine::RenderWorld and RenderSkybox, start and end, and where the world is drawn: LUZ-RT2 notes what they wrote in the display list
        set(maximo_camera_call "maximo::camera::note_layer(0x${site}u, c.r[4].w[0]);")
    endif()
    if(site STREQUAL "0019CAD0")  # PWorld::Render in a cut scene: view at sp+32, projection at sp+96
        set(maximo_camera_call "maximo::camera::note_cut_camera(c.r[29].w[0]);")
    endif()
    if(site STREQUAL "00165F14")  # Player::Execute, before Player::PlingCheck and after it
        set(maximo_camera_call "maximo::actions::before_interaction(c.r[16].w[0]);")
    elseif(site STREQUAL "00165F1C")
        set(maximo_camera_call "maximo::actions::after_interaction(c.r[16].w[0]);")
    elseif(site STREQUAL "00133950")  # FontNode::FontNode
        set(maximo_camera_call "maximo::actions::name_keys(c.r[6].w[0], c.r[29].w[0]);")
    endif()
    string(REPLACE "\nL_${site}:\n" "\nL_${site}:\n    ${maximo_camera_call}\n"
        maximo_camera_source "${maximo_camera_source}")
    get_filename_component(maximo_camera_name "${maximo_camera_unit}" NAME)
    set(maximo_camera_generated "${CMAKE_CURRENT_BINARY_DIR}/maximo-camera/${maximo_camera_name}")
    if("${maximo_camera_unit}" STREQUAL "${maximo_camera_generated}")  # second site in a unit already copied: just rewrite it
        file(CONFIGURE OUTPUT "${maximo_camera_generated}" CONTENT "${maximo_camera_source}" @ONLY)
    else()
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${maximo_camera_unit}")
        file(CONFIGURE OUTPUT "${maximo_camera_generated}" CONTENT "#include \"maximo_camera.hpp\"\n#include \"maximo_actions.hpp\"\n${maximo_camera_source}" @ONLY)
        list(REMOVE_ITEM PS2_UNITS "${maximo_camera_unit}")
        list(APPEND PS2_UNITS "${maximo_camera_generated}")
    endif()
endforeach()

