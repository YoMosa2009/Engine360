# Engine360 Xbox Series X|S (and Windows UWP) build: a UWP app for Xbox Developer Mode, on the Direct3D 11 backend.
# Needs Visual Studio with "Universal Windows Platform development" + "C++ (v14x) Universal Windows Platform tools"
# and a Windows 10/11 SDK. Normally run through tools/build.sh xbox-series <game>; by hand:
#   cmake -S engine/platform/xbox_series -B build/<game>/xbox-series -G "Visual Studio 18 2026" -A x64
#         -DCMAKE_SYSTEM_NAME=WindowsStore -DCMAKE_SYSTEM_VERSION=10.0 -DE360_GAME_DIR=<game> -DE360_SHADER_DIR=<dir>
#   cmake --build build/<game>/xbox-series --config Release
# E360_SHADER_DIR holds e360_shaders.gen.h + shader_bundle.inc from: python tools/build_shaders.py --platform d3d11
cmake_minimum_required(VERSION 3.21)
project(Engine360Game CXX)
if(NOT CMAKE_SYSTEM_NAME STREQUAL "WindowsStore")
  message(FATAL_ERROR "configure with -DCMAKE_SYSTEM_NAME=WindowsStore -DCMAKE_SYSTEM_VERSION=10.0")
endif()
set(E360_GAME_DIR "" CACHE PATH "the game folder (game.cpp, shaders/, data/)")
set(E360_SHADER_DIR "" CACHE PATH "generated shader headers (tools/build_shaders.py --platform d3d11)")
set(E360_GAME_NAME "Engine360Game" CACHE STRING "package display name (letters and digits)")
set(E360_CERT "" CACHE FILEPATH "signing certificate .pfx whose subject is CN=Engine360 Developer (tools/xbox_series_cert.ps1)")
if(NOT E360_GAME_DIR OR NOT E360_SHADER_DIR)
  message(FATAL_ERROR "set E360_GAME_DIR and E360_SHADER_DIR")
endif()
get_filename_component(ENGINE "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)
set(CMAKE_CXX_STANDARD 17)

file(GLOB GAME_SOURCES "${E360_GAME_DIR}/*.cpp" "${E360_GAME_DIR}/src/*.cpp")
set(SOURCES
  ${CMAKE_CURRENT_SOURCE_DIR}/main_uwp.cpp
  ${ENGINE}/src/app.cpp
  ${ENGINE}/src/audio.cpp
  ${ENGINE}/src/draw2d.cpp
  ${ENGINE}/src/assets.cpp
  ${ENGINE}/platform/d3d11/d3d11.cpp
  ${ENGINE}/platform/d3d11/d3d11_compile.cpp
  ${GAME_SOURCES})

# Package manifest and tiles.
configure_file(${CMAKE_CURRENT_SOURCE_DIR}/Package.appxmanifest.in ${CMAKE_CURRENT_BINARY_DIR}/Package.appxmanifest @ONLY)
file(GLOB ASSETS "${CMAKE_CURRENT_SOURCE_DIR}/Assets/*.png")
set_property(SOURCE ${ASSETS} PROPERTY VS_DEPLOYMENT_CONTENT 1)
set_property(SOURCE ${ASSETS} PROPERTY VS_DEPLOYMENT_LOCATION "Assets")
# The game's data folder ships inside the package (read with e360::readFile / loadWav). tools/build.sh passes the
# built data folder (<game>/data plus converted <game>/assets) as E360_DATA_DIR.
set(E360_DATA_DIR "${E360_GAME_DIR}/data" CACHE PATH "the data folder to package")
file(GLOB_RECURSE DATA RELATIVE "${E360_DATA_DIR}" "${E360_DATA_DIR}/*")
set(DATA_FILES "")
foreach(f ${DATA})
  set(src "${E360_DATA_DIR}/${f}")
  get_filename_component(dir "data/${f}" DIRECTORY)
  set_property(SOURCE ${src} PROPERTY VS_DEPLOYMENT_CONTENT 1)
  set_property(SOURCE ${src} PROPERTY VS_DEPLOYMENT_LOCATION "${dir}")
  list(APPEND DATA_FILES ${src})
endforeach()

add_executable(game WIN32 ${SOURCES} ${CMAKE_CURRENT_BINARY_DIR}/Package.appxmanifest ${ASSETS} ${DATA_FILES})
target_compile_definitions(game PRIVATE E360_D3D11 E360_UWP NOMINMAX UNICODE _UNICODE)
target_include_directories(game PRIVATE ${ENGINE}/platform/d3d11/include ${ENGINE}/platform/d3d11 ${ENGINE}/include ${E360_SHADER_DIR})
target_compile_options(game PRIVATE /EHsc /permissive- /bigobj /W3 /wd4273)
target_link_libraries(game PRIVATE d3d11 dxgi xaudio2 windowsapp)
set_target_properties(game PROPERTIES VS_WINDOWS_TARGET_PLATFORM_MIN_VERSION 10.0.17763.0
  VS_GLOBAL_CppWinRTOptimized true VS_GLOBAL_AppxBundle Never VS_GLOBAL_AppxPackageSigningEnabled true)
if(E360_CERT)
  set_target_properties(game PROPERTIES VS_GLOBAL_PackageCertificateKeyFile "${E360_CERT}")
endif()
