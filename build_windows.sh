#!/bin/bash
# Cross-compiles XXX-TOOLS.exe (64-bit Windows) with MinGW-w64.
set -e
cd "$(dirname "$0")"
OUT=build/win
mkdir -p $OUT/obj
CXX="x86_64-w64-mingw32-g++-posix"
FLAGS="-std=c++17 -O2 -DNDEBUG -DUNICODE -D_UNICODE -D_WIN32_WINNT=0x0A00 -DWINVER=0x0A00 -DNOMINMAX -Wall -Wno-unused-function -Wno-missing-field-initializers -Ithird_party/imgui -Ithird_party/imgui/backends"
IMGUI="third_party/imgui/imgui.cpp third_party/imgui/imgui_draw.cpp third_party/imgui/imgui_tables.cpp third_party/imgui/imgui_widgets.cpp third_party/imgui/backends/imgui_impl_win32.cpp third_party/imgui/backends/imgui_impl_dx11.cpp"
APP=$(ls src/core/*.cpp src/ui/*.cpp src/win/*.cpp)
OBJS=""
pids=""
for f in $IMGUI $APP; do
  o=$OUT/obj/$(echo $f | tr '/' '_').o
  if [ ! -f $o ] || [ $f -nt $o ] || [[ $f == src/* ]]; then
    ( $CXX $FLAGS -c $f -o $o 2>&1 | sed "s|^|[$f] |" ) &
    pids="$pids $!"
  fi
  OBJS="$OBJS $o"
done
for p in $pids; do wait $p; done
x86_64-w64-mingw32-windres -I res res/app.rc -O coff -o $OUT/obj/app_res.o
$CXX -o $OUT/XXX-TOOLS.exe $OBJS $OUT/obj/app_res.o -static -static-libgcc -static-libstdc++ -mwindows -municode -s \
  -ld3d11 -ldxgi -ld3dcompiler -ldwmapi -lgdi32 -luser32 -lshell32 -lole32 -loleaut32 -luuid -lwbemuuid \
  -lpowrprof -lpdh -liphlpapi -lwlanapi -lws2_32 -lwinmm -lversion -lshlwapi -ladvapi32 -lsetupapi -limm32 -lwindowscodecs -lbcrypt -lwinhttp -lavrt
ls -la $OUT/XXX-TOOLS.exe
