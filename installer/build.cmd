@echo off
rem Builds LiteShellSetupHelper.exe, and builds and runs tests\setup_test.cpp. build.ps1 then packs the setup.
setlocal
cd /d "%~dp0"
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
where cl >nul 2>nul || for /f "usebackq delims=" %%i in (`"%VSWHERE%" -latest -products * -property installationPath`) do call "%%i\VC\Auxiliary\Build\vcvars64.bat" >nul
if not exist build\tests mkdir build\tests
set "LIBS=ole32.lib oleaut32.lib shell32.lib user32.lib advapi32.lib"
rc /nologo /fo build\helper.res helper.rc || exit /b 1
cl /nologo /std:c++17 /EHsc /O1 /MT /W4 /guard:cf /I..\libs\litelib /DUNICODE /D_UNICODE /Fobuild\ /Fe:build\LiteShellSetupHelper.exe helper.cpp build\helper.res ^
  /link /SUBSYSTEM:WINDOWS /CETCOMPAT /DEPENDENTLOADFLAG:0x800 %LIBS% || exit /b 1
cl /nologo /std:c++20 /EHsc /W4 /I..\libs\litelib /DUNICODE /D_UNICODE /DNOMINMAX /Fobuild\tests\ /Fe:build\tests\setup_test.exe ^
  tests\setup_test.cpp ..\hub\Updater.cpp ..\libs\litelib\ini.cpp /link %LIBS% windowsapp.lib || exit /b 1
.\build\tests\setup_test.exe || exit /b 1
echo SETUP_OK
