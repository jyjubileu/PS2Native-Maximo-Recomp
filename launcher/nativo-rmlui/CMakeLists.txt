# Protótipo ReX Native (REX-NATIVE-01): C++17 + SDL3 + RmlUi 6.3 (OpenGL 3.3) + FreeType, compilado com o llvm-mingw.
# As dependências ficam fora do Git, em toolchain\native-ui (baixadas e conferidas na REX-NATIVE-01):
#   cmake -S launcher\nativo-rmlui -B <build> -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_COMPILER=clang++
#         -DREX_DEPS=C:\MaximoRex-Fenix\toolchain\native-ui
cmake_minimum_required(VERSION 3.20)
project(MaximoReXNative CXX RC)  # RC: recursos.rc (versão do exe, REX-NATIVE-09)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(REX_DEPS "" CACHE PATH "pasta toolchain\\native-ui (SDL3, RmlUi, FreeType)")
if(NOT REX_DEPS)
    message(FATAL_ERROR "Defina -DREX_DEPS=<toolchain\\native-ui>")
endif()
set(SDL3_DIR "${REX_DEPS}/sdl3/SDL3-3.4.20/x86_64-w64-mingw32/lib/cmake/SDL3")
find_package(SDL3 3.4 REQUIRED CONFIG)
set(RML_BACKENDS "${REX_DEPS}/rmlui-src/RmlUi-6.3/Backends")

add_executable(MaximoReX-Native WIN32
    src/main.cpp
    recursos.rc
    "${RML_BACKENDS}/RmlUi_Platform_SDL.cpp"
    "${RML_BACKENDS}/RmlUi_Renderer_GL3.cpp")
target_include_directories(MaximoReX-Native PRIVATE "${REX_DEPS}/rmlui/include" "${RML_BACKENDS}")
target_compile_definitions(MaximoReX-Native PRIVATE RMLUI_STATIC_LIB RMLUI_SDL_VERSION_MAJOR=3)
target_link_libraries(MaximoReX-Native PRIVATE
    "${REX_DEPS}/rmlui/lib/librmlui.a" "${REX_DEPS}/freetype/lib/libfreetype.a" SDL3::SDL3 opengl32
    mfreadwrite mfplat mfuuid ole32)  # músicas do jogador (src/musica.hpp)
# libc++ e o runtime do mingw estáticos: ao lado do exe só fica o SDL3.dll
target_link_options(MaximoReX-Native PRIVATE -static -s)
