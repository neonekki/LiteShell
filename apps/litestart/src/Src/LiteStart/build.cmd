@echo off
rem Builds LiteStart.exe and LiteHook.dll (Release x64) into ..\..\build\bin\Release64.
setlocal
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq delims=" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSDIR=%%i"
if not defined VSDIR (echo Visual Studio C++ tools not found & exit /b 1)
call "%VSDIR%\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
cd /d "%~dp0"
set OUT=..\..\build\bin\Release64
set OBJ=..\..\build\obj\LiteStart
if not exist %OUT% mkdir %OUT%
if not exist %OBJ% mkdir %OBJ%
rc /nologo /fo %OBJ%\LiteStart.res LiteStart.rc || exit /b 1
cl /nologo /MP /Ithird_party /I..\..\..\..\..\libs\litelib /std:c++20 /EHsc /O2 /GL /Gy /W3 /MT /DUNICODE /D_UNICODE /Fo%OBJ%\ /Fe%OUT%\LiteStart.exe main.cpp window.cpp panel.cpp gfx.cpp motion.cpp controls.cpp menus.cpp pins.cpp classic.cpp bar.cpp searchview.cpp a11y.cpp lists.cpp hook.cpp shell.cpp search.cpp raycast.cpp prefs.cpp install.cpp ..\..\..\..\..\libs\litelib\ini.cpp %OBJ%\LiteStart.res ^
  /link /LTCG /manifest:embed /manifestinput:LiteStart.manifest /subsystem:windows /DELAYLOAD:d3d11.dll /DELAYLOAD:d2d1.dll /DELAYLOAD:dwrite.dll /DELAYLOAD:oleacc.dll delayimp.lib user32.lib gdi32.lib dwmapi.lib shcore.lib windowsapp.lib CoreMessaging.lib d2d1.lib d3d11.lib ^
  dxgi.lib dwrite.lib windowscodecs.lib shell32.lib ole32.lib advapi32.lib dxguid.lib powrprof.lib secur32.lib oleacc.lib oleaut32.lib || exit /b 1
cl /nologo /I..\..\..\..\..\libs\litelib /std:c++20 /O2 /W3 /MT /DUNICODE /D_UNICODE /LD /Fo%OBJ%\ /Fe%OUT%\LiteHook.dll litehook.cpp /link user32.lib ole32.lib /NOIMPLIB /NOEXP || exit /b 1
