@echo off
rem Builds XXX-TOOLS.exe with Visual Studio 2022 ("Desktop development with C++") and CMake.
rem Run it from "x64 Native Tools Command Prompt for VS 2022" in this folder.
setlocal
cd /d "%~dp0"
where cmake >nul 2>nul || (echo CMake not found. Open "x64 Native Tools Command Prompt for VS 2022" and run this again. & exit /b 1)
cmake -S . -B build\vs -A x64 || goto :fail
cmake --build build\vs --config Release || goto :fail
echo.
echo Done: build\vs\Release\XXX-TOOLS.exe
exit /b 0
:fail
echo.
echo Build failed - see the messages above.
exit /b 1
