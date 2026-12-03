# Requiem — SDK de mods et remaster pour Hitman: Blood Money (PC, 32 bits).
#
# Deux DLL :
#   nvCPL.dll            chargeur, posé à côté de HitmanBloodMoney.exe : le jeu
#                        le charge seul au démarrage (sonde SLI de NVIDIA)
#   Requiem/Requiem.dll  le cœur : accroche Direct3D 9, journal, interface
#
# Le jeu est en 32 bits : compiler avec l'environnement x86 de Visual Studio
# (tools\compiler.cmd s'en charge).
cmake_minimum_required(VERSION 3.20)
project(Requiem C CXX)

if(NOT CMAKE_SIZEOF_VOID_P EQUAL 4)
    message(FATAL_ERROR "Requiem se compile en 32 bits (vcvars32.bat) : le jeu est un exécutable x86.")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded") # rien à installer à côté

set(GAME_INSTALL_PATH "C:/Program Files (x86)/Steam/steamapps/common/Hitman Blood Money" CACHE PATH "Dossier du jeu")

file(STRINGS "${CMAKE_SOURCE_DIR}/VERSION" REQUIEM_VERSION LIMIT_COUNT 1)
string(STRIP "${REQUIEM_VERSION}" REQUIEM_VERSION)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/VERSION")

add_compile_definitions(WIN32_LEAN_AND_MEAN NOMINMAX UNICODE _UNICODE _CRT_SECURE_NO_WARNINGS REQUIEM_VERSION="${REQUIEM_VERSION}")
add_compile_options(/utf-8 /permissive- /W3)

include(FetchContent)
set(FETCHCONTENT_QUIET ON)

# MinHook (BSD-2) : détours des fonctions de d3d9.dll.
FetchContent_Declare(minhook URL https://github.com/TsudaKageyu/minhook/archive/refs/tags/v1.3.3.tar.gz)
FetchContent_GetProperties(minhook)
if(NOT minhook_POPULATED)
    FetchContent_Populate(minhook)
endif()

# Dear ImGui (MIT) : l'interface en jeu, avec ses moteurs Win32 et DirectX 9.
FetchContent_Declare(imgui URL https://github.com/ocornut/imgui/archive/refs/tags/v1.91.9.tar.gz)
FetchContent_GetProperties(imgui)
if(NOT imgui_POPULATED)
    FetchContent_Populate(imgui)
endif()

# ---------------------------------------------------------------- nvCPL.dll
add_library(Chargeur SHARED src/chargeur/nvCPL.cpp src/chargeur/nvCPL.def)
set_target_properties(Chargeur PROPERTIES OUTPUT_NAME "nvCPL")

# ---------------------------------------------------------------- Requiem.dll
add_library(Requiem SHARED
    src/requiem/Requiem.cpp
    src/requiem/Journal.cpp
    src/requiem/Reglages.cpp
    src/requiem/Jeu.cpp
    src/requiem/Motifs.cpp
    src/requiem/Rendu.cpp
    src/requiem/Interface.cpp
    src/requiem/Capture.cpp
    src/requiem/Videos.cpp
    ${minhook_SOURCE_DIR}/src/buffer.c
    ${minhook_SOURCE_DIR}/src/hook.c
    ${minhook_SOURCE_DIR}/src/trampoline.c
    ${minhook_SOURCE_DIR}/src/hde/hde32.c
    ${imgui_SOURCE_DIR}/imgui.cpp
    ${imgui_SOURCE_DIR}/imgui_draw.cpp
    ${imgui_SOURCE_DIR}/imgui_tables.cpp
    ${imgui_SOURCE_DIR}/imgui_widgets.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_win32.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_dx9.cpp
)
target_include_directories(Requiem PRIVATE
    src/requiem
    ${minhook_SOURCE_DIR}/include
    ${imgui_SOURCE_DIR}
    ${imgui_SOURCE_DIR}/backends
)
target_link_libraries(Requiem PRIVATE d3d9 user32 gdi32)
# Les sources des bibliothèques tierces gardent leurs propres avertissements.
set_source_files_properties(
    ${minhook_SOURCE_DIR}/src/buffer.c ${minhook_SOURCE_DIR}/src/hook.c
    ${minhook_SOURCE_DIR}/src/trampoline.c ${minhook_SOURCE_DIR}/src/hde/hde32.c
    PROPERTIES COMPILE_OPTIONS "/W0")

# ---------------------------------------------------------------- installation
install(TARGETS Chargeur RUNTIME DESTINATION "${GAME_INSTALL_PATH}")
install(TARGETS Requiem RUNTIME DESTINATION "${GAME_INSTALL_PATH}/Requiem")
