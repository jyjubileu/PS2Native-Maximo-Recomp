# The game's OPTIONS in the F1 menu (host/maximo_options.hpp): calls maximo::options at the entry of the OPTIONS screen
# (MaximoMain::Options, 0x00137350) and of the start of every frame (MaxEngine::InitRenderFrame, 0x00132B70), in private copies of
# the generated units (or of the copy another of these scripts already made). And EXIT GAME, the fourth line of the title's menu
# (0x00139270): after its lines are made (0x001393D0, and 0x00139784 coming back from the difficulty), where up or down moves the
# choice (0x001395AC, going on at 0x001395CC) and where the title leaves with that line chosen (0x00138E50).
# The pause menu's five lines: PauseDisplay (0x0013FF10) and, in PauseCheck, where the state is read (0x0014025C), up or down
# (0x00140788), "quit game?" (0x001404C0) and its answer (0x00140568), the card's screen (0x00153A30, 0x001537D0) and its end
# (0x00140718), and the main loop after the level (0x001399B0).
# And Interface::LoadingDisplay (0x00146510), so that a load does not wait for a new frame at every 32 KB.
foreach(entry IN ITEMS "00137350:options_screen" "00132B70:frame_start" "001393D0:title_lines" "00139784:title_lines" "001395AC:title_step" "00138E50:title_exit" "00146510:loading_display"
        "0013FF10:pause_lines" "0014025C:pause_choice" "00140788:pause_step" "001404C0:pause_quit" "00140568:pause_answer"
        "00153A30:card_open" "001537D0:card_run" "00140718:card_done" "001399B0:loaded_game")
    string(REPLACE ":" ";" parts "${entry}")
    list(GET parts 0 site)
    list(GET parts 1 hook)
    set(entered TRUE)
    if(hook STREQUAL "title_lines")
        set(line "if (maximo::options::title_lines(c, depth, 0x${site}u)) return;")
    elseif(hook STREQUAL "title_step")
        set(line "if (maximo::options::title_step(c)) goto L_001395CC;")
        set(entered FALSE)
    elseif(hook STREQUAL "title_exit")
        set(line "maximo::options::title_exit();")
        set(entered FALSE)
    elseif(hook STREQUAL "pause_choice")
        set(line "switch (maximo::options::pause_choice(c)) { case maximo::options::Pause::move: goto L_00140748; case maximo::options::Pause::resume: goto L_0014015C; default: break; }")
        set(entered FALSE)
    elseif(hook STREQUAL "pause_step")
        set(line "if (maximo::options::pause_step(c)) goto L_001407D8;")
        set(entered FALSE)
    elseif(hook STREQUAL "pause_answer")
        set(line "{ bool stay; if (maximo::options::pause_answer(c, depth, stay)) return; if (stay) goto L_00140638; }")
    elseif(hook STREQUAL "loaded_game")
        set(line "maximo::options::loaded_game(c);")
    else()
        set(line "if (maximo::options::${hook}(c, depth)) return;")
    endif()
    set(options_unit "")
    foreach(unit IN LISTS PS2_UNITS)
        file(STRINGS "${unit}" found REGEX "^L_${site}:$" LIMIT_COUNT 1)
        if(found)
            set(options_unit "${unit}")
            break()
        endif()
    endforeach()
    if(NOT options_unit)
        message(FATAL_ERROR "The game's OPTIONS in F1 need the generated Maximo PAL unit with 0x${site}")
    endif()
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${options_unit}")
    file(READ "${options_unit}" options_source)
    string(REPLACE "\r\n" "\n" options_source "${options_source}")
    string(FIND "${options_source}" "\nL_${site}:\n" at)
    string(FIND "${options_source}" "\nL_${site}:\n" last REVERSE)
    if(at EQUAL -1 OR NOT at EQUAL last OR (entered AND NOT options_source MATCHES "case [0-9]+u: goto L_${site};"))
        message(FATAL_ERROR "Unexpected generated code: no single label L_${site} for the game's OPTIONS")
    endif()
    string(REPLACE "\nL_${site}:\n" "\nL_${site}:\n    ${line}\n"
        options_source "${options_source}")
    get_filename_component(options_name "${options_unit}" NAME)
    set(options_generated "${CMAKE_CURRENT_BINARY_DIR}/maximo-options/${options_name}")
    file(CONFIGURE OUTPUT "${options_generated}" CONTENT "#include \"maximo_options.hpp\"\n${options_source}" @ONLY)
    list(REMOVE_ITEM PS2_UNITS "${options_unit}")
    list(APPEND PS2_UNITS "${options_generated}")
endforeach()
