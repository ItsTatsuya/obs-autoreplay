@echo off
rem Builds and runs the plugin's unit tests (naming, quality map, hotkey hook, voice trigger) and the naming microbenchmark.
rem Usage: tools\tests\build.cmd [bench]     (run scripts\setup-deps.ps1 once first)
setlocal
if /i not "%~1"=="step" call "%~dp0..\..\scripts\env.cmd" >nul || exit /b 1
cd /d "%~dp0"
set "QT=%~dp0..\..\.deps\qt"
set "SRC=%~dp0..\..\plugin\src"
set "SHERPA=%~dp0..\..\.deps\sherpa"
set "OUT=%~dp0out"
if not exist "%OUT%" mkdir "%OUT%"
set CFLAGS=/nologo /std:c++20 /O2 /EHsc /MD /utf-8 /permissive- /W3 /Zc:__cplusplus /DNOMINMAX /DWIN32_LEAN_AND_MEAN /DUNICODE /D_UNICODE /I"%QT%\include" /I"%QT%\include\QtCore" /Fo"%OUT%\\"
set LIBS="%QT%\lib\Qt6Core.lib"
set "PATH=%QT%\bin;%PATH%"

if /i "%~1"=="step" goto %~2

if /i "%~1"=="bench" (
  cl %CFLAGS% /Ob2 /Oi /Ot naming_bench.cpp ref\naming_ref.cpp ref\naming_gemini.cpp "%SRC%\naming.cpp" /Fe"%OUT%\naming_bench.exe" /link %LIBS% >"%OUT%\build.log" || (type "%OUT%\build.log" & exit /b 1)
  "%OUT%\naming_bench.exe"
  exit /b %errorlevel%
)

set FAILED=0
call :parallel c_naming c_hotkey c_quality c_voice
if %FAILED%==1 (echo. & echo BUILD FAILED & exit /b 1)
rem the voice engine reads its model from one folder, as in the installed plugin
if not exist "%OUT%\model" mkdir "%OUT%\model"
copy /y "%~dp0..\..\.deps\voice-model\*" "%OUT%\model" >nul || exit /b 1
copy /y "%~dp0..\..\plugin\data\voice\*" "%OUT%\model" >nul || exit /b 1
call :parallel t_naming t_quality t_units t_speech
rem these two measure times and send real key presses, so nothing else runs next to them
call :parallel t_hotkey
call :parallel t_lifecycle
if %FAILED%==1 (echo. & echo TESTS FAILED & exit /b 1)
echo. & echo ALL TESTS PASSED
exit /b 0

rem ---- runs the named steps at the same time, prints their output, sets FAILED=1 if one fails
:parallel
for %%S in (%*) do (
  if exist "%OUT%\%%S.rc" del "%OUT%\%%S.rc"
  start "" /b cmd /c ""%~f0" step %%S >"%OUT%\%%S.log" 2>&1"
)
:wait
for %%S in (%*) do if not exist "%OUT%\%%S.rc" (ping -n 2 127.0.0.1 >nul & goto wait)
for %%S in (%*) do (
  type "%OUT%\%%S.log"
  findstr /x "0" "%OUT%\%%S.rc" >nul || (echo %%S FAILED & set FAILED=1)
)
exit /b 0

:c_naming
cl %CFLAGS% naming_test.cpp ref\naming_ref.cpp "%SRC%\naming.cpp" /Fe"%OUT%\naming_test.exe" /link %LIBS%
goto done
:c_hotkey
cl %CFLAGS% hotkey_test.cpp /Fe"%OUT%\hotkey_test.exe" /link user32.lib
goto done
:c_quality
cl %CFLAGS% quality_map_test.cpp /Fe"%OUT%\quality_map_test.exe" /link %LIBS%
goto done
:c_voice
cl %CFLAGS% /I"%SHERPA%" voice_test.cpp "%SRC%\voice.cpp" /Fe"%OUT%\voice_test.exe" /link /OPT:REF /OPT:ICF %LIBS% "%SHERPA%\lib\*.lib" ole32.lib sapi.lib user32.lib advapi32.lib propsys.lib
goto done
:t_naming
"%OUT%\naming_test.exe"
goto done
:t_quality
"%OUT%\quality_map_test.exe"
goto done
:t_hotkey
"%OUT%\hotkey_test.exe"
goto done
:t_units
"%OUT%\voice_test.exe" units "%OUT%" "%OUT%\model"
goto done
:t_speech
"%OUT%\voice_test.exe" speech "%OUT%" "%OUT%\model"
goto done
:t_lifecycle
"%OUT%\voice_test.exe" lifecycle "%OUT%" "%OUT%\model"
goto done

:done
set RC=%errorlevel%
>"%OUT%\%~2.tmp" echo %RC%
move /y "%OUT%\%~2.tmp" "%OUT%\%~2.rc" >nul
exit /b %RC%
