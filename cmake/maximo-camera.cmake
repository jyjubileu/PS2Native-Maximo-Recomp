# Modern camera (SLES_517.59 PAL, ReverseEngineering/Controle/CAMERA-03-NATIVA.md): calls maximo::camera::hook at labels of the
# CameraFollow code (head camera branch 0x00177BF8, view matrix 0x0017831C, L1 check 0x00178D4C, Init/Reset 0x001793C0/0x00179600) and of
# CameraCutManager::StartCutCamera (0x0017C700), in private copies of the generated units. The hook does nothing unless the modern camera
# is on (host/maximo_camera.cpp). It calls no guest code, so the sites need not be entries. The units are looked up by label in PS2_UNITS,
# so a unit that another maximo-*.cmake already replaced is chained on its copy.
set(maximo_camera_sites 00178D0C 00177BF8 0017831C 00178D4C 001793C0 00179600 0017C700)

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
    string(REPLACE "\nL_${site}:\n" "\nL_${site}:\n    maximo::camera::hook(c, depth, 0x${site}u);\n"
        maximo_camera_source "${maximo_camera_source}")
    get_filename_component(maximo_camera_name "${maximo_camera_unit}" NAME)
    set(maximo_camera_generated "${CMAKE_CURRENT_BINARY_DIR}/maximo-camera/${maximo_camera_name}")
    if("${maximo_camera_unit}" STREQUAL "${maximo_camera_generated}")  # second site in a unit already copied: just rewrite it
        file(CONFIGURE OUTPUT "${maximo_camera_generated}" CONTENT "${maximo_camera_source}" @ONLY)
    else()
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${maximo_camera_unit}")
        file(CONFIGURE OUTPUT "${maximo_camera_generated}" CONTENT "#include \"maximo_camera.hpp\"\n${maximo_camera_source}" @ONLY)
        list(REMOVE_ITEM PS2_UNITS "${maximo_camera_unit}")
        list(APPEND PS2_UNITS "${maximo_camera_generated}")
    endif()
endforeach()

