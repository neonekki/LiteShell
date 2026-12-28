@echo off
rem Builds LiteBar's test version and runs every check. Takes about 80 seconds, never touches the real taskbar.
setlocal
cd /d "%~dp0"
call ..\build.bat test
if errorlevel 1 exit /b 1
out\settings_test.exe
if errorlevel 1 exit /b 1
out\bar_host.exe --test
