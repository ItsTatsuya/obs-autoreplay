@echo off
rem Sets up MSVC x64 + CMake/Ninja for the build scripts. Call with: call "%~dp0..\scripts\env.cmd"
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq delims=" %%I in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSINSTALL=%%I"
if not defined VSINSTALL (echo Visual Studio C++ build tools not found. & exit /b 1)
call "%VSINSTALL%\VC\Auxiliary\Build\vcvars64.bat" >nul 2>&1
rem CMake + Ninja: use PATH if present, otherwise the WinLibs package from winget.
where cmake >nul 2>&1 && where ninja >nul 2>&1 && exit /b 0
for /d %%D in ("%LOCALAPPDATA%\Microsoft\WinGet\Packages\BrechtSanders.WinLibs*") do set "PATH=%PATH%;%%D\mingw64\bin"
where cmake >nul 2>&1 || (echo CMake not found. & exit /b 1)
where ninja >nul 2>&1 || (echo Ninja not found. & exit /b 1)
exit /b 0
