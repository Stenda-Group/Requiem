# Requiem — mod SDK and remaster for Hitman: Blood Money (PC, 32-bit).
#
# Two DLLs:
#   nvCPL.dll            loader, placed next to HitmanBloodMoney.exe: the game
#                        loads it by itself at start-up (NVIDIA SLI probe)
#   Requiem/Requiem.dll  the core: Direct3D 9 hooks, log, in-game menu
#
# The game is 32-bit: build with Visual Studio's x86 environment
# (tools\build.cmd takes care of it).
cmake_minimum_required(VERSION 3.20)
project(Requiem C CXX)

if(NOT CMAKE_SIZEOF_VOID_P EQUAL 4)
    message(FATAL_ERROR "Requiem must be built as 32-bit (vcvars32.bat): the game is an x86 executable.")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded") # nothing to install alongside

set(GAME_INSTALL_PATH "C:/Program Files (x86)/Steam/steamapps/common/Hitman Blood Money" CACHE PATH "Game folder")

file(STRINGS "${CMAKE_SOURCE_DIR}/VERSION" REQUIEM_VERSION LIMIT_COUNT 1)
string(STRIP "${REQUIEM_VERSION}" REQUIEM_VERSION)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/VERSION")

add_compile_definitions(WIN32_LEAN_AND_MEAN NOMINMAX UNICODE _UNICODE _CRT_SECURE_NO_WARNINGS REQUIEM_VERSION="${REQUIEM_VERSION}")
add_compile_options("$<$<COMPILE_LANGUAGE:C,CXX>:/utf-8;/permissive-;/W3>")
# Numeric form for the version resources ("0.1.0" -> 0,1,0,0), read by the launcher.
string(REPLACE "." "," REQUIEM_VERSION_COMMAS "${REQUIEM_VERSION}")
set(REQUIEM_VERSION_COMMAS "${REQUIEM_VERSION_COMMAS},0")

include(FetchContent)
set(FETCHCONTENT_QUIET ON)

# MinHook (BSD-2): function hooks.
FetchContent_Declare(minhook URL https://github.com/TsudaKageyu/minhook/archive/refs/tags/v1.3.3.tar.gz)
FetchContent_GetProperties(minhook)
if(NOT minhook_POPULATED)
    FetchContent_Populate(minhook)
endif()

# Dear ImGui (MIT): the in-game menu, with its Win32 and DirectX 9 backends.
FetchContent_Declare(imgui URL https://github.com/ocornut/imgui/archive/refs/tags/v1.91.9.tar.gz)
FetchContent_GetProperties(imgui)
if(NOT imgui_POPULATED)
    FetchContent_Populate(imgui)
endif()

# nlohmann/json (MIT): the release list of the update check.
FetchContent_Declare(json URL https://github.com/nlohmann/json/releases/download/v3.11.3/include.zip)
FetchContent_GetProperties(json)
if(NOT json_POPULATED)
    FetchContent_Populate(json)
endif()

# ---------------------------------------------------------------- nvCPL.dll
add_library(Loader SHARED src/loader/nvCPL.cpp src/loader/nvCPL.def)
set_target_properties(Loader PROPERTIES OUTPUT_NAME "nvCPL")

# ---------------------------------------------------------------- Requiem.dll
option(REQUIEM_NEXUS "Build without the online update (Nexus Mods)" OFF)
add_library(Requiem SHARED
    src/requiem/Requiem.cpp
    src/requiem/Campaign.cpp
    src/requiem/Cues.cpp
    src/requiem/Requiem.rc
    src/requiem/Log.cpp
    src/requiem/Settings.cpp
    src/requiem/Game.cpp
    src/requiem/Pattern.cpp
    src/requiem/Render.cpp
    src/requiem/Overlay.cpp
    src/requiem/Screenshot.cpp
    src/requiem/Videos.cpp
    src/requiem/Display.cpp
    src/requiem/UiScale.cpp
    src/requiem/Input.cpp
    src/requiem/Textures.cpp
    src/requiem/Missions.cpp
    src/requiem/Profiles.cpp
    src/requiem/MainMenu.cpp
    src/requiem/Movement.cpp
    src/requiem/Instinct.cpp
    src/requiem/Sound.cpp
    src/requiem/Muffle.cpp
    src/requiem/Player.cpp
    src/requiem/Items.cpp
    src/requiem/Actors.cpp
    src/requiem/GameText.cpp
    src/requiem/Identity.cpp
    src/requiem/FreeCam.cpp
    src/requiem/Mods.cpp
    src/requiem/Awareness.cpp
    src/requiem/Escort.cpp
    src/requiem/Rating.cpp
    src/requiem/Arsenal.cpp
    src/requiem/Photo.cpp
    src/requiem/Studio.cpp
    src/requiem/Post.cpp
    src/requiem/Developer.cpp
    src/requiem/Fxaa.cpp
    src/requiem/Detail.cpp
    src/requiem/Gamepad.cpp
    $<IF:$<BOOL:${REQUIEM_NEXUS}>,src/requiem/UpdateOffline.cpp,src/requiem/Update.cpp>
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
    ${json_SOURCE_DIR}/include
)
target_link_libraries(Requiem PRIVATE d3d9 dxguid user32 gdi32 bcrypt shell32 ole32 oleaut32 windowscodecs)
# The Nexus Mods build never goes online (no update): see src/requiem/UpdateOffline.cpp.
if(NOT REQUIEM_NEXUS)
    target_link_libraries(Requiem PRIVATE winhttp)
endif()
# Requiem's own sounds are built into the DLL (assets/sounds, found through the include path).
set(REQUIEM_RC_DEFINITIONS "REQUIEM_VERSION_COMMAS=${REQUIEM_VERSION_COMMAS}")
if(EXISTS "${CMAKE_SOURCE_DIR}/assets/sounds/instinct.wav")
    list(APPEND REQUIEM_RC_DEFINITIONS REQUIEM_INSTINCT_SOUND)
    target_include_directories(Requiem PRIVATE assets/sounds)
endif()
# The interface sounds (Cues.cpp), made by tools/ui_sounds.py.
if(EXISTS "${CMAKE_SOURCE_DIR}/assets/sounds/objective.wav")
    list(APPEND REQUIEM_RC_DEFINITIONS REQUIEM_UI_SOUNDS)
    target_include_directories(Requiem PRIVATE assets/sounds)
endif()
set_source_files_properties(src/requiem/Requiem.rc PROPERTIES COMPILE_DEFINITIONS "${REQUIEM_RC_DEFINITIONS}")
target_link_options(Requiem PRIVATE /MAP)
# Third-party sources keep their own warnings.
set_source_files_properties(
    ${minhook_SOURCE_DIR}/src/buffer.c ${minhook_SOURCE_DIR}/src/hook.c
    ${minhook_SOURCE_DIR}/src/trampoline.c ${minhook_SOURCE_DIR}/src/hde/hde32.c
    PROPERTIES COMPILE_OPTIONS "/W0")

# ---------------------------------------------------------------- example mod
# A mod needs nothing but sdk/RequiemMod.h: see sdk/example/ExampleMod.c.
add_library(ExampleMod SHARED sdk/example/ExampleMod.c)

# ---------------------------------------------------------------- 3D sound
# The game asks DirectSound for hardware 3D and EAX 3.0, which Windows has not had since
# Vista. DSOAL (kcat, LGPL 2.1) is a dsound.dll that answers those calls through OpenAL Soft
# (kcat, LGPL 2.1), EAX included, with HRTF for headphones. Both are built here from their
# official sources (pinned by hash) and installed into Requiem/audio; the launcher copies them
# next to the game when "3D sound" is on, OpenAL Soft as dsoal-aldrv.dll, the name DSOAL loads.
include(ExternalProject)
set(AUDIO_OUT "${CMAKE_BINARY_DIR}/audio")
set(AUDIO_ARGS
    -G Ninja -DCMAKE_BUILD_TYPE=Release
    "-DCMAKE_C_COMPILER=${CMAKE_C_COMPILER}" "-DCMAKE_CXX_COMPILER=${CMAKE_CXX_COMPILER}"
    -DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded -DCMAKE_POLICY_DEFAULT_CMP0091=NEW)
ExternalProject_Add(openal_soft
    URL https://github.com/kcat/openal-soft/archive/refs/tags/1.25.2.tar.gz
    URL_HASH SHA256=fb27e5839aa11f0e5b9d33756965291fad5d6909ab928ea1f796f4a1a6877894
    CMAKE_ARGS ${AUDIO_ARGS} -DLIBTYPE=SHARED -DFORCE_STATIC_VCRT=ON -DALSOFT_EAX=ON
        -DALSOFT_UTILS=OFF -DALSOFT_EXAMPLES=OFF -DALSOFT_TESTS=OFF -DALSOFT_INSTALL=OFF
        -DALSOFT_UPDATE_BUILD_VERSION=OFF -DALSOFT_ENABLE_MODULES=OFF
    BUILD_COMMAND ${CMAKE_COMMAND} --build <BINARY_DIR> -j 4
    INSTALL_COMMAND ${CMAKE_COMMAND} -E make_directory "${AUDIO_OUT}"
        COMMAND ${CMAKE_COMMAND} -E copy <BINARY_DIR>/OpenAL32.dll "${AUDIO_OUT}/dsoal-aldrv.dll"
        COMMAND ${CMAKE_COMMAND} -E copy <SOURCE_DIR>/COPYING "${AUDIO_OUT}/OpenAL-Soft.txt"
    BUILD_BYPRODUCTS "${AUDIO_OUT}/dsoal-aldrv.dll"
    DOWNLOAD_EXTRACT_TIMESTAMP ON)
ExternalProject_Add(dsoal
    URL https://github.com/kcat/dsoal/archive/7ce0fbd4a2f40a8417af0a1e418b44e0c29c7bdf.tar.gz
    URL_HASH SHA256=9ad4fab26fa1b84fdc831729c7ff4732e63861220cce1483d2da7c452ed01964
    CMAKE_ARGS ${AUDIO_ARGS} -DDSOAL_UPDATE_BUILD_VERSION=OFF
    BUILD_COMMAND ${CMAKE_COMMAND} --build <BINARY_DIR> -j 4
    INSTALL_COMMAND ${CMAKE_COMMAND} -E make_directory "${AUDIO_OUT}"
        COMMAND ${CMAKE_COMMAND} -E copy <BINARY_DIR>/dsound.dll "${AUDIO_OUT}/dsound.dll"
        COMMAND ${CMAKE_COMMAND} -E copy <SOURCE_DIR>/LICENSE "${AUDIO_OUT}/DSOAL.txt"
    BUILD_BYPRODUCTS "${AUDIO_OUT}/dsound.dll"
    DOWNLOAD_EXTRACT_TIMESTAMP ON)

# ---------------------------------------------------------------- installation
install(TARGETS Loader RUNTIME DESTINATION "${GAME_INSTALL_PATH}")
install(TARGETS Requiem RUNTIME DESTINATION "${GAME_INSTALL_PATH}/Requiem")
install(TARGETS ExampleMod RUNTIME DESTINATION "${GAME_INSTALL_PATH}/Requiem/mods")
install(FILES "${AUDIO_OUT}/dsound.dll" "${AUDIO_OUT}/dsoal-aldrv.dll" DESTINATION "${GAME_INSTALL_PATH}/Requiem/audio")
install(FILES "${AUDIO_OUT}/DSOAL.txt" "${AUDIO_OUT}/OpenAL-Soft.txt" DESTINATION "${GAME_INSTALL_PATH}/Requiem/licences")
# the launcher, built by tools\build.cmd (dotnet), next to the game
install(FILES "${CMAKE_BINARY_DIR}/launcher/Requiem.exe" DESTINATION "${GAME_INSTALL_PATH}" OPTIONAL)
