# Standalone build of the CMPLX launcher.
#
# The launcher has no client DLL embedded. On first launch it downloads
# client.dll from:
#   https://github.com/Ne0n1xx/CMPLX-Client/releases/latest/download/client.dll
#
# Requires CMake 3.20+, Visual Studio 2022 C++ and git (for FetchContent).
cmake_minimum_required(VERSION 3.20)
project(CMPLXLauncher LANGUAGES CXX RC)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Single portable exe: no VC++ redistributable.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "" FORCE)
endif()

include(FetchContent)

FetchContent_Declare(
  imgui
  GIT_REPOSITORY https://github.com/ocornut/imgui.git
  GIT_TAG v1.91.5
  GIT_SHALLOW TRUE
)
FetchContent_MakeAvailable(imgui)

FetchContent_Declare(
  json
  GIT_REPOSITORY https://github.com/nlohmann/json.git
  GIT_TAG v3.11.3
  GIT_SHALLOW TRUE
)
FetchContent_MakeAvailable(json)

add_library(imgui_lib STATIC
  ${imgui_SOURCE_DIR}/imgui.cpp
  ${imgui_SOURCE_DIR}/imgui_draw.cpp
  ${imgui_SOURCE_DIR}/imgui_tables.cpp
  ${imgui_SOURCE_DIR}/imgui_widgets.cpp
  ${imgui_SOURCE_DIR}/backends/imgui_impl_win32.cpp
  ${imgui_SOURCE_DIR}/backends/imgui_impl_dx11.cpp
)
target_include_directories(imgui_lib PUBLIC
  ${imgui_SOURCE_DIR}
  ${imgui_SOURCE_DIR}/backends
)
target_compile_definitions(imgui_lib PUBLIC IMGUI_DEFINE_MATH_OPERATORS)
target_link_libraries(imgui_lib PUBLIC d3d11 dxgi dwmapi)
target_compile_options(imgui_lib PRIVATE /utf-8)

add_executable(CMPLX WIN32
  src/main.cpp
  src/ui.cpp
  src/core.cpp
  src/discord.cpp
  src/zip.cpp
  src/http.cpp
  resources/launcher.rc
)

target_include_directories(CMPLX PRIVATE
  src
  ${json_SOURCE_DIR}/single_include/nlohmann
)

target_link_libraries(CMPLX PRIVATE
  imgui_lib d3d11 dxgi d3dcompiler dwmapi shell32 ole32 winhttp bcrypt comdlg32 shlwapi advapi32 comctl32
)

target_compile_options(CMPLX PRIVATE /W4 /permissive- /utf-8 /EHsc
  $<$<CONFIG:Release>:/O2 /GL /Gy>)
target_link_options(CMPLX PRIVATE $<$<CONFIG:Release>:/LTCG /OPT:REF /OPT:ICF> /MANIFEST:NO)
target_compile_definitions(CMPLX PRIVATE
  UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS
  CMPLX_LAUNCHER_VERSION="1.3"
)

set_target_properties(CMPLX PROPERTIES
  OUTPUT_NAME "CMPLX"
  PREFIX ""
  SUFFIX ".exe"
)