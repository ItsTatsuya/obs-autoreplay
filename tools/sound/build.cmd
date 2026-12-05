@echo off
setlocal
call "%~dp0..\..\scripts\env.cmd" || exit /b 1
cd /d "%~dp0"
set Q=%~dp0..\..\.deps\qt
cl /nologo /std:c++20 /Zc:__cplusplus /permissive- /EHsc /MD /O2 /utf-8 /DUNICODE /D_UNICODE /DNOMINMAX /D_USE_MATH_DEFINES /I"%Q%\include" /I"%Q%\include\QtCore" sound_test.cpp ..\..\plugin\src\sound.cpp /Fe:sound_test.exe /link /LIBPATH:"%Q%\lib" Qt6Core.lib user32.lib winmm.lib || exit /b 1
copy /y "%Q%\bin\Qt6Core.dll" . >nul
echo built
