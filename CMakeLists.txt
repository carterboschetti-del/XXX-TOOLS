# XXX-TOOLS - CMake build (Visual Studio 2022 or MinGW-w64 / MSYS2).
#   Visual Studio:  build.bat   (or: cmake -S . -B build\vs -A x64 && cmake --build build\vs --config Release)
#   MSYS2 MinGW:    cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release && cmake --build build
cmake_minimum_required(VERSION 3.16)
project(XXX-TOOLS VERSION 1.0.0 LANGUAGES CXX RC)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release)
endif()

if(NOT WIN32)
  message(FATAL_ERROR "XXX-TOOLS is a Windows app. On Linux, cross-compile with build_windows.sh instead.")
endif()

file(GLOB APP_SOURCES CONFIGURE_DEPENDS
  ${CMAKE_SOURCE_DIR}/src/core/*.cpp
  ${CMAKE_SOURCE_DIR}/src/ui/*.cpp
  ${CMAKE_SOURCE_DIR}/src/win/*.cpp)

set(IMGUI_DIR ${CMAKE_SOURCE_DIR}/third_party/imgui)
set(IMGUI_SOURCES
  ${IMGUI_DIR}/imgui.cpp
  ${IMGUI_DIR}/imgui_draw.cpp
  ${IMGUI_DIR}/imgui_tables.cpp
  ${IMGUI_DIR}/imgui_widgets.cpp
  ${IMGUI_DIR}/backends/imgui_impl_win32.cpp
  ${IMGUI_DIR}/backends/imgui_impl_dx11.cpp)

add_executable(XXX-TOOLS WIN32 ${APP_SOURCES} ${IMGUI_SOURCES} res/app.rc)

target_include_directories(XXX-TOOLS PRIVATE ${IMGUI_DIR} ${IMGUI_DIR}/backends ${CMAKE_SOURCE_DIR}/res)
target_compile_definitions(XXX-TOOLS PRIVATE
  UNICODE _UNICODE _WIN32_WINNT=0x0A00 WINVER=0x0A00 NOMINMAX
  $<$<NOT:$<CONFIG:Debug>>:NDEBUG>)

target_link_libraries(XXX-TOOLS PRIVATE
  d3d11 dxgi d3dcompiler dwmapi gdi32 user32 shell32 ole32 oleaut32 uuid wbemuuid
  powrprof pdh iphlpapi wlanapi ws2_32 winmm version shlwapi advapi32 setupapi imm32 windowscodecs bcrypt winhttp avrt)

if(MSVC)
  # /utf-8: sources are UTF-8. Static CRT so the exe runs without the VC++ redistributable.
  target_compile_options(XXX-TOOLS PRIVATE /utf-8 /EHsc /W3)
  target_compile_definitions(XXX-TOOLS PRIVATE _CRT_SECURE_NO_WARNINGS)
  set_property(TARGET XXX-TOOLS PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
  # res/app.rc already embeds the manifest (administrator + per-monitor DPI), so don't add a second one.
  target_link_options(XXX-TOOLS PRIVATE /MANIFEST:NO)
else()
  set_source_files_properties(${APP_SOURCES} PROPERTIES COMPILE_OPTIONS "-Wall;-Wno-unused-function;-Wno-missing-field-initializers")
  target_link_options(XXX-TOOLS PRIVATE -municode -static -static-libgcc -static-libstdc++ $<$<CONFIG:Release>:-s>)
endif()
