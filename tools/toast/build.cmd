@echo off
setlocal
call "%~dp0..\..\scripts\env.cmd" || exit /b 1
cd /d "%~dp0"
set Q=%~dp0..\..\.deps\qt
cl /nologo /std:c++20 /Zc:__cplusplus /permissive- /EHsc /MD /O2 /utf-8 /DUNICODE /D_UNICODE /DNOMINMAX /I"%Q%\include" /I"%Q%\include\QtCore" /I"%Q%\include\QtGui" /I"%Q%\include\QtWidgets" toast_preview.cpp ..\..\plugin\src\overlay.cpp /Fe:toast_preview.exe /link /LIBPATH:"%Q%\lib" Qt6Core.lib Qt6Gui.lib Qt6Widgets.lib user32.lib shell32.lib || exit /b 1
if not exist platforms mkdir platforms
copy /y "%Q%\bin\Qt6Core.dll" . >nul & copy /y "%Q%\bin\Qt6Gui.dll" . >nul & copy /y "%Q%\bin\Qt6Widgets.dll" . >nul
copy /y "%Q%\plugins\platforms\qwindows.dll" platforms\ >nul
echo built
