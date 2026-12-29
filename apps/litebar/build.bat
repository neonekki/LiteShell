@echo off
rem build.bat         builds TaskbarLite.exe and TaskbarLiteTap.dll here
rem build.bat test    builds their test version and the test host in tests\out
setlocal
cd /d "%~dp0"

set "OUT=."
set "TEST="
if /i "%~1"=="test" set "OUT=tests\out" & set "TEST=/DLITEBAR_TEST"
if not exist %OUT% mkdir %OUT%

set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" (
    echo Visual Studio installer not found.
    exit /b 1
)

for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSDIR=%%i"
if not defined VSDIR (
    echo Visual Studio with the C++ toolset was not found.
    exit /b 1
)

call "%VSDIR%\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 exit /b 1

set "CC=cl /nologo /utf-8 /std:c++20 /W4 /wd4100 /DUNICODE /D_UNICODE %TEST% /O1 /MT /EHsc /I..\..\libs\litelib /Fo%OUT%\\"
set "INI=..\..\libs\litelib\ini.cpp"

rc /nologo /fo %OUT%\TaskbarLite.res TaskbarLite.rc
if errorlevel 1 exit /b 1

%CC% /LD TaskbarLiteTap.cpp %INI% /Fe:%OUT%\TaskbarLiteTap.dll /link /MANIFEST:EMBED,ID=2 "/MANIFESTDEPENDENCY:type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'" comctl32.lib user32.lib gdi32.lib advapi32.lib oleaut32.lib WindowsApp.lib
if errorlevel 1 exit /b 1

%CC% TaskbarLite.cpp %INI% %OUT%\TaskbarLite.res /Fe:%OUT%\TaskbarLite.exe /link /SUBSYSTEM:WINDOWS user32.lib advapi32.lib
if errorlevel 1 exit /b 1

if defined TEST (
    %CC% tests\bar_host.cpp %INI% /Fe:%OUT%\bar_host.exe /link /MANIFEST:EMBED /MANIFESTINPUT:tests\bar_host.manifest.xml user32.lib gdi32.lib advapi32.lib WindowsApp.lib
    if errorlevel 1 exit /b 1
    %CC% tests\settings_test.cpp %INI% /Fe:%OUT%\settings_test.exe /link user32.lib advapi32.lib
    if errorlevel 1 exit /b 1
)

del %OUT%\*.obj %OUT%\*.lib %OUT%\*.exp %OUT%\TaskbarLite.res 2>nul
echo BUILD_OK
