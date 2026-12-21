XXX-TOOLS 2.6.0
PC optimizer for Roblox, Valorant and Fortnite, with an auto clicker, macros,
Voice Changer, Timer Resolution, Shaders (screen color filters for games) and Themes.

Full guide (every page and button explained):
https://claude.ai/artifact/DBiNf3TpygLkSRWjDS2DNH


HOW TO RUN IT
1. Right-click XXX-TOOLS.zip and choose "Extract All". Keep the folder somewhere
   it can stay, like Documents. Don't run it from inside the zip.
2. Double-click XXX-TOOLS.exe and click "Yes" when Windows asks for permission.
   It needs administrator rights to change power plans, startup apps and network
   settings.
3. If a blue "Windows protected your PC" box appears, click "More info", then
   "Run anyway". Windows shows this for any new app that isn't code-signed.
   If your antivirus blocks the app, don't turn your antivirus off - ask for help
   instead.
4. Click "Let's go", wait for the Health Check, fix the red and yellow items, then
   click "Optimize my PC".

Needs Windows 10 or 11 (64-bit).


GOOD TO KNOW
- Closing the window keeps XXX-TOOLS running in the tray (next to the clock) so
  Auto Boost and the hotkeys work. Right-click the tray icon to quit.
- Hotkeys: F6 = auto clicker start/stop, F7 = macro play/stop,
  F8 = macro record/stop. Change them in Settings.
- Shaders (Tools > Shaders): brighter, more colorful games. Ctrl+Alt+V turns the
  shader on/off anywhere, Ctrl+Alt+N switches to the next preset. A small helper
  (XXX-TOOLS.exe --shader-host) keeps it working when the app is closed and
  after a restart; turn that off on the Shaders page if you don't want it.
- Voice Changer (Tools > Voice Changer, new in 2.6): change your pitch and add
  reverb live, with presets. To use it in Discord or games, install the free
  VB-CABLE (vb-audio.com): XXX-TOOLS sends your changed voice to "CABLE Input"
  and you pick "CABLE Output" as your microphone there. "Hear myself" plays it
  on your headphones. XXX-TOOLS must be running (the tray is fine).
- Timer Resolution (Tools > Timer Resolution, new in 2.2): makes Windows check its
  timers up to 2,000 times a second instead of 64, for smoother frame pacing and
  lower input delay. Auto-tune tests your PC and picks the most accurate value
  (0.5 ms isn't always the best). It stays on while XXX-TOOLS runs (tray too), can
  run only while gaming and pauses on battery. On Windows 11, "Apply to every app
  and game" makes games use it too (needs one restart).
- Themes (Tools > Themes): pick a color theme or your own colors, and add a
  background picture. The default theme is Black & White. Got a mod code? Type it
  in the Mod codes box at the bottom of the Themes page.
- Updates install themselves (2.5 and newer): XXX-TOOLS checks its GitHub page
  shortly after it starts and then every 3 hours, downloads a newer version and
  installs it the next time it starts, or straight away while it's in the tray
  and you're not gaming. A download is only installed if it's newer and signed
  with the XXX-TOOLS update key. Settings > Updates shows what's happening, has
  "Check now" and "Update now" buttons and lets you turn this off.
  New versions come from github.com/carterboschetti-del/XXX-TOOLS.
  (Publishing a version: source/tools/publish_update.py, with the private key
  that's kept outside this folder. Never share that key.)
- Everything XXX-TOOLS changes can be put back with Settings > Undo all changes.
  "Optimize my PC" can also create a Windows restore point first.
- Safety lock (on by default): the auto clicker and macros pause while Valorant or
  Fortnite is the active window, because using them there can get accounts banned.
- XXX-TOOLS keeps its settings, macros, activity log and the saved original
  settings in %APPDATA%\XXX-TOOLS.
- Used an earlier version (called XXX, or SmoothPlay before that)? XXX-TOOLS
  takes over its settings, macros and undo data automatically the first time it
  starts, and closes the old copy if it's still running.


WHAT'S IN THIS FOLDER
XXX-TOOLS.exe   the app (ready to run)
README.txt       this file
source\          the full C++ source code


BUILDING IT YOURSELF (optional)
The source is C++17 (Win32 + Direct3D 11 + Dear ImGui). Pick one:

A) Visual Studio 2022 with "Desktop development with C++":
   open "x64 Native Tools Command Prompt for VS 2022", go to the source folder,
   run build.bat. The exe appears in build\vs\Release.

B) MSYS2 (MinGW-w64), in the "MSYS2 UCRT64" terminal:
   pacman -S --needed mingw-w64-ucrt-x86_64-gcc mingw-w64-ucrt-x86_64-cmake mingw-w64-ucrt-x86_64-ninja
   cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
   cmake --build build

C) From Linux (cross-compile): ./build_windows.sh  (needs the mingw-w64 "posix" g++)

The included XXX-TOOLS.exe was built with MinGW-w64 (GCC 13). The CMake build is
tested with MinGW-w64 too; the Visual Studio route uses the same CMake file but
hasn't been tried with a real Visual Studio install yet.

Source layout:
  src\core\   settings, health check, shader math and shared types (no Windows code)
  src\win\    everything that talks to Windows (tweaks, network, cleaner,
              startup apps, clicker, macros, game detection, shaders,
              pictures, updates, main window)
  src\ui\     the pages you see
  res\        the app picture (logo_source.png -> icon.ico and logo_rgba.inc),
              manifest (admin + DPI) and version info
  third_party\imgui\   Dear ImGui 1.90.1 (MIT license, see LICENSE.txt there)
