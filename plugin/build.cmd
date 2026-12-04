@echo off
rem Repeatable build: configures (if needed) and builds RelWithDebInfo /MD with MSVC + Ninja.
rem Run scripts\setup-deps.ps1 once first.
setlocal
call "%~dp0..\scripts\env.cmd" || exit /b 1
cd /d "%~dp0"
if not exist build\build.ninja (
  cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo -DCMAKE_C_COMPILER=cl -DCMAKE_CXX_COMPILER=cl || exit /b 1
)
cmake --build build || exit /b 1
echo.
echo Built: %~dp0build\obs-autoreplay.dll
