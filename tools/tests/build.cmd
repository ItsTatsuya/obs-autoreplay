@echo off
rem Builds and runs the plugin's unit tests (naming, quality map, hotkey hook, voice trigger) and the naming microbenchmark.
rem Usage: tools\tests\build.cmd [bench]     (run scripts\setup-deps.ps1 once first)
setlocal
call "%~dp0..\..\scripts\env.cmd" >nul || exit /b 1
cd /d "%~dp0"
set "QT=%~dp0..\..\.deps\qt"
set "SRC=%~dp0..\..\plugin\src"
set "OUT=%~dp0out"
if not exist "%OUT%" mkdir "%OUT%"
set CFLAGS=/nologo /std:c++20 /O2 /EHsc /MD /utf-8 /permissive- /W3 /Zc:__cplusplus /DNOMINMAX /DWIN32_LEAN_AND_MEAN /DUNICODE /D_UNICODE /I"%QT%\include" /I"%QT%\include\QtCore" /Fo"%OUT%\\"
set LIBS="%QT%\lib\Qt6Core.lib"
set "PATH=%QT%\bin;%PATH%"

cl %CFLAGS% naming_test.cpp ref\naming_ref.cpp "%SRC%\naming.cpp" /Fe"%OUT%\naming_test.exe" /link %LIBS% >"%OUT%\build.log" || (type "%OUT%\build.log" & exit /b 1)
cl %CFLAGS% hotkey_test.cpp /Fe"%OUT%\hotkey_test.exe" /link user32.lib >>"%OUT%\build.log" || (type "%OUT%\build.log" & exit /b 1)
cl %CFLAGS% quality_map_test.cpp /Fe"%OUT%\quality_map_test.exe" /link %LIBS% >>"%OUT%\build.log" || (type "%OUT%\build.log" & exit /b 1)
cl %CFLAGS% voice_test.cpp "%SRC%\voice.cpp" /Fe"%OUT%\voice_test.exe" /link %LIBS% ole32.lib sapi.lib user32.lib >>"%OUT%\build.log" || (type "%OUT%\build.log" & exit /b 1)

if /i "%~1"=="bench" (
  cl %CFLAGS% /Ob2 /Oi /Ot naming_bench.cpp ref\naming_ref.cpp ref\naming_gemini.cpp "%SRC%\naming.cpp" /Fe"%OUT%\naming_bench.exe" /link %LIBS% >>"%OUT%\build.log" || (type "%OUT%\build.log" & exit /b 1)
  "%OUT%\naming_bench.exe"
  exit /b %errorlevel%
)

set FAILED=0
"%OUT%\naming_test.exe" || set FAILED=1
"%OUT%\quality_map_test.exe" || set FAILED=1
"%OUT%\hotkey_test.exe" || set FAILED=1
"%OUT%\voice_test.exe" "%OUT%" || set FAILED=1
if %FAILED%==1 (echo. & echo TESTS FAILED & exit /b 1)
echo. & echo ALL TESTS PASSED
