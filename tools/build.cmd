@echo off
rem Builds the D3D11 test programs: ar_testgame.exe (fullscreen game-capture target) and ar_bench.exe
rem (uncapped benchmark with a timestamp barcode). See README.md.
setlocal
call "%~dp0..\scripts\env.cmd" >nul || exit /b 1
cd /d "%~dp0"
cl /nologo /O2 /EHsc /utf-8 testgame.cpp /Fe:ar_testgame.exe /link d3d11.lib dxgi.lib user32.lib /SUBSYSTEM:WINDOWS || exit /b 1
cl /nologo /O2 /EHsc /utf-8 bench.cpp /Fe:ar_bench.exe /link d3d11.lib dxgi.lib d3dcompiler.lib user32.lib || exit /b 1
del /q *.obj 2>nul
