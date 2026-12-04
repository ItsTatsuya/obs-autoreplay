@echo off
setlocal
set "ISCC=%ProgramFiles(x86)%\Inno Setup 6\ISCC.exe"
if not exist "%ISCC%" set "ISCC=%LOCALAPPDATA%\Programs\Inno Setup 6\ISCC.exe"
if not exist "%ISCC%" set "ISCC=%ProgramFiles%\Inno Setup 6\ISCC.exe"
if not exist "%ISCC%" (echo ISCC.exe not found. Install Inno Setup 6. & exit /b 1)
"%ISCC%" "%~dp0obs-autoreplay.iss"
if errorlevel 1 exit /b 1
echo.
echo Output: %~dp0Output\
dir /b "%~dp0Output\*.exe"
