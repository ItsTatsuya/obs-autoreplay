@echo off
rem Builds installer\Output\obs-autoreplay-<version>-setup.exe from plugin\build (run plugin\build.cmd first).
setlocal
set "ISCC=%ProgramFiles(x86)%\Inno Setup 6\ISCC.exe"
if not exist "%ISCC%" set "ISCC=%LOCALAPPDATA%\Programs\Inno Setup 6\ISCC.exe"
if not exist "%ISCC%" set "ISCC=%ProgramFiles%\Inno Setup 6\ISCC.exe"
if not exist "%ISCC%" (echo ISCC.exe not found. Install Inno Setup 6. & exit /b 1)
for /f "tokens=3" %%V in ('findstr /b /c:"project(obs-autoreplay VERSION" "%~dp0..\plugin\CMakeLists.txt"') do set "VER=%%V"
if not defined VER (echo Could not read the version from plugin\CMakeLists.txt. & exit /b 1)
if not exist "%~dp0..\plugin\build\obs-autoreplay.dll" (echo Build the plugin first: plugin\build.cmd & exit /b 1)
"%ISCC%" /DMyAppVersion=%VER% "%~dp0obs-autoreplay.iss"
if errorlevel 1 exit /b 1
echo.
echo Output: %~dp0Output\
dir /b "%~dp0Output\*.exe"
