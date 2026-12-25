cmake_minimum_required(VERSION 3.24)
project(OpenCiM VERSION 1.0.7 LANGUAGES C CXX
        DESCRIPTION "Open source engine reimplementation for Cities in Motion")

option(OPENCIM_BUILD_APP "Build the graphical application (needs SDL3 and OpenGL)" ON)
option(OPENCIM_BUILD_TESTS "Build the test suite" ON)
option(OPENCIM_BUNDLED_ZLIB "Download zlib even if the system provides it" OFF)
option(OPENCIM_WERROR "Treat warnings as errors" OFF)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE RelWithDebInfo CACHE STRING "Build type" FORCE)
endif()

include(cmake/Dependencies.cmake)

# Include the dependency notices with binary distributions.
set(opencim_notices "${CMAKE_CURRENT_BINARY_DIR}/third-party-licenses")
file(MAKE_DIRECTORY "${opencim_notices}")
if(OPENCIM_BUILD_APP)
  if(SDL3_SOURCE_DIR AND EXISTS "${SDL3_SOURCE_DIR}/LICENSE.txt")
    configure_file("${SDL3_SOURCE_DIR}/LICENSE.txt" "${opencim_notices}/SDL.txt" COPYONLY)
  else()
    configure_file(cmake/licenses/SDL.txt "${opencim_notices}/SDL.txt" COPYONLY)
  endif()
  configure_file("${imgui_src_SOURCE_DIR}/LICENSE.txt" "${opencim_notices}/DearImGui.txt" COPYONLY)
endif()
if(OPENCIM_BUILD_APP OR OPENCIM_BUILD_TESTS)
  configure_file("${miniaudio_SOURCE_DIR}/LICENSE" "${opencim_notices}/miniaudio.txt" COPYONLY)
endif()
if(zlib_SOURCE_DIR AND EXISTS "${zlib_SOURCE_DIR}/LICENSE")
  configure_file("${zlib_SOURCE_DIR}/LICENSE" "${opencim_notices}/zlib.txt" COPYONLY)
elseif(EXISTS "${ZLIB_INCLUDE_DIR}/zlib.h")
  # The system version's public header starts with its copyright and licence.
  file(READ "${ZLIB_INCLUDE_DIR}/zlib.h" zlib_header LIMIT 4096)
  string(REGEX MATCH "^/\\*[^*]*\\*/" zlib_notice "${zlib_header}")
  if(zlib_notice)
    file(WRITE "${opencim_notices}/zlib.txt" "${zlib_notice}\n")
  endif()
endif()

add_library(opencim_warnings INTERFACE)
if(WIN32)
  # windows.h (through miniaudio and others) must not define min and max.
  add_compile_definitions(NOMINMAX)
endif()
if(MSVC)
  target_compile_options(opencim_warnings INTERFACE /W4 /utf-8)
  target_compile_definitions(opencim_warnings INTERFACE _CRT_SECURE_NO_WARNINGS)
else()
  target_compile_options(opencim_warnings INTERFACE -Wall -Wextra -Wpedantic -Wshadow)
endif()
if(OPENCIM_WERROR)
  target_compile_options(opencim_warnings INTERFACE $<IF:$<BOOL:${MSVC}>,/WX,-Werror>)
endif()

# Everything that does not draw: usable from tools, tests and a future server.
add_library(opencim_engine STATIC
  src/core/Log.cpp
  src/core/Parallel.cpp
  src/core/Paths.cpp
  src/steam/SteamLocator.cpp
  src/steam/Vdf.cpp
  src/vfs/GsArchive.cpp
  src/vfs/GsWriter.cpp
  src/vfs/Vfs.cpp
  src/game/TramRoads.cpp
  src/formats/Bmp.cpp
  src/formats/Dds.cpp
  src/formats/GridMap.cpp
  src/formats/Timeline.cpp
  src/formats/Material.cpp
  src/formats/ObjectMesh.cpp
  src/formats/Skeleton.cpp
  src/game/CitizenRules.cpp
  src/game/City.cpp
  src/game/GraphicsSettings.cpp
  src/game/IntegrityCheck.cpp
  src/game/Lighting.cpp
  src/game/Location.cpp
  src/game/MapList.cpp
  src/game/ObjectCatalog.cpp
  src/game/Palettes.cpp
  src/game/Terrain.cpp
  src/game/WaterSurface.cpp
  src/game/Texts.cpp
  src/game/VehicleCapacity.cpp
  src/game/RealisticCity.cpp
  src/game/Calendar.cpp
  src/game/Weather.cpp
  src/game/ParticleEffect.cpp
  src/game/FirefighterModel.cpp
  src/game/WalkCycle.cpp
  src/game/VehicleAnimation.cpp
  src/sim/Citizens.cpp
  src/sim/MapPicture.cpp
  src/sim/Company.cpp
  src/sim/Pedestrians.cpp
  src/sim/RoadNetwork.cpp
  src/sim/Simulation.cpp
  src/sim/WorldVehicles.cpp
  src/sim/Traffic.cpp
  src/sim/Metro.cpp
  src/sim/Roads.cpp
  src/sim/Rails.cpp
  src/sim/Transit.cpp
  src/script/Compiler.cpp
  src/script/Interpreter.cpp
  src/script/Library.cpp
  src/script/Parser.cpp
  src/script/StateMachine.cpp
  src/script/Value.cpp
  src/ui/Clock.cpp
  src/ui/VehicleWear.cpp
  src/ui/Economy.cpp
  src/ui/Constants.cpp
  src/ui/Controls.cpp
  src/ui/DisplayCutout.cpp
  src/ui/Font.cpp
  src/ui/Graph.cpp
  src/ui/CameraFollow.cpp
  src/ui/FreeCamera.cpp
  src/ui/GraphicsMenu.cpp
  src/ui/MainMenu.cpp
  src/ui/UpdateCheck.cpp
  src/ui/Remastered.cpp
    src/ui/Grid.cpp
    src/ui/GridPlayer.cpp
    src/ui/TransitObjects.cpp
  src/ui/SandboxMenu.cpp
  src/ui/Scene.cpp
  src/ui/Sound.cpp
  src/ui/Text.cpp
  src/ui/UiEngine.cpp)
target_include_directories(opencim_engine PUBLIC src)
# Ways on foot are looked for on several cores (sim/Pedestrians.cpp).
find_package(Threads REQUIRED)
target_link_libraries(opencim_engine PUBLIC Threads::Threads)
# Embed OpenCiM's menu artwork so the application can run from any folder.
set(kofi_icon "${CMAKE_CURRENT_SOURCE_DIR}/src/ui/assets/kofi.dds")
set(open_logo "${CMAKE_CURRENT_SOURCE_DIR}/src/ui/assets/open-logo.dds")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${kofi_icon}" "${open_logo}")
file(READ "${kofi_icon}" kofi_icon_hex HEX)
string(REGEX REPLACE "(..)" "0x\\1,\n" kofi_icon_bytes "${kofi_icon_hex}")
file(READ "${open_logo}" open_logo_hex HEX)
string(REGEX REPLACE "(..)" "0x\\1,\n" open_logo_bytes "${open_logo_hex}")
file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/generated/MenuArtwork.h"
  CONTENT "#pragma once\n#include <cstdint>\ninline constexpr std::uint8_t kKofiIcon[] = {\n@kofi_icon_bytes@};\ninline constexpr std::uint8_t kOpenLogo[] = {\n@open_logo_bytes@};\n" @ONLY)
target_include_directories(opencim_engine PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")
target_compile_definitions(opencim_engine PUBLIC OPENCIM_VERSION="${PROJECT_VERSION}")
# Content built into OpenCiM besides the game's (content/). A release carries
# it beside the executable instead (core/Paths.cpp).
target_compile_definitions(opencim_engine PRIVATE OPENCIM_CONTENT_DIR="${CMAKE_CURRENT_SOURCE_DIR}/content")
target_link_libraries(opencim_engine PUBLIC ZLIB::ZLIB PRIVATE opencim_warnings)
if(WIN32)
  target_link_libraries(opencim_engine PRIVATE advapi32)
endif()

add_executable(opencim-cli src/cli/main.cpp)
target_link_libraries(opencim-cli PRIVATE opencim_engine opencim_warnings)

if(OPENCIM_BUILD_APP OR OPENCIM_BUILD_TESTS)
  add_library(opencim_audio STATIC src/audio/Mixer.cpp src/audio/Sirens.cpp)
  target_include_directories(opencim_audio SYSTEM PRIVATE ${miniaudio_SOURCE_DIR})
  target_link_libraries(opencim_audio PUBLIC opencim_engine PRIVATE opencim_warnings ${CMAKE_DL_LIBS})
  if(UNIX)
    target_link_libraries(opencim_audio PRIVATE m)
  endif()
endif()

if(OPENCIM_BUILD_APP)
  add_executable(opencim
    src/app/App.cpp
    src/app/AssetExplorer.cpp
    src/app/CompanyPanel.cpp
    src/app/LinePanel.cpp
    src/app/MacIcon.cpp
    src/app/MacDisplay.cpp
    src/app/Soundscape.cpp
    src/app/main.cpp
    src/render/Bloom.cpp
    src/render/CityRenderer.cpp
    src/render/UiRenderer.cpp
    src/render/Gl.cpp
    src/render/Shader.cpp
    src/render/TextureCache.cpp)
  target_link_libraries(opencim PRIVATE opencim_engine opencim_audio opencim_warnings SDL3::SDL3 imgui OpenGL::GL)
  install(TARGETS opencim RUNTIME DESTINATION bin)
  # The game's own icon (src/app/assets): the .icns of its Steam shortcut and
  # the icon of Cities In Motion.exe, with a 256 px image added.
  if(WIN32)
    file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/generated/opencim.rc"
      CONTENT "1 ICON \"${CMAKE_CURRENT_SOURCE_DIR}/src/app/assets/opencim.ico\"\n")
    target_sources(opencim PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated/opencim.rc")
  endif()
  if(APPLE)
    set(mac_icon "${CMAKE_CURRENT_SOURCE_DIR}/src/app/assets/opencim.icns")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${mac_icon}")
    file(READ "${mac_icon}" mac_icon_hex HEX)
    string(REGEX REPLACE "(..)" "0x\\1," mac_icon_bytes "${mac_icon_hex}")
    file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/generated/MacIconData.h"
      CONTENT "#pragma once\ninline constexpr unsigned char kMacIcon[] = {@mac_icon_bytes@};\n" @ONLY)
    target_include_directories(opencim PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")
    target_compile_definitions(opencim PRIVATE OPENCIM_MAC_ICON)
    target_link_libraries(opencim PRIVATE "-framework AppKit")
    # The executable's icon in the Finder.
    add_custom_command(TARGET opencim POST_BUILD
      COMMAND "${CMAKE_CURRENT_SOURCE_DIR}/cmake/set-mac-icon.sh" "${mac_icon}" "$<TARGET_FILE:opencim>"
      VERBATIM)
  endif()
endif()
install(TARGETS opencim-cli RUNTIME DESTINATION bin)
install(DIRECTORY content DESTINATION bin PATTERN ".DS_Store" EXCLUDE)
install(FILES LICENSE README.md THIRD_PARTY.md COMPATIBILITY.md DESTINATION share/doc/opencim)
install(DIRECTORY docs/formats DESTINATION share/doc/opencim/docs)
install(FILES docs/MODDING.md DESTINATION share/doc/opencim/docs)
install(FILES "docs/RELEASE-${PROJECT_VERSION}.md" DESTINATION share/doc/opencim/docs OPTIONAL)
install(DIRECTORY "${opencim_notices}/" DESTINATION share/doc/opencim/third-party-licenses)

if(OPENCIM_BUILD_TESTS)
  enable_testing()
  add_subdirectory(tests)
endif()
