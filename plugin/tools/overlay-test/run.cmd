@echo off
set "PATH=C:\Program Files\obs-studio\bin\64bit;%PATH%"
set "QT_PLUGIN_PATH=C:\Program Files\obs-studio\bin\64bit"
set "QT_QPA_PLATFORM_PLUGIN_PATH=C:\Program Files\obs-studio\bin\64bit\platforms"
"%~dp0build\overlay-test.exe" %*
