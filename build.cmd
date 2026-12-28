@echo off
rem Builds every LiteShell app (Release x64). Each app keeps its own build script and output folder.
setlocal
call "%~dp0apps\litestart\src\Src\LiteStart\build.cmd" || (echo LiteStart build failed & exit /b 1)
rem Its exit code is the number of failed checks (search ranking, calculator).
start "" /wait "%~dp0apps\litestart\src\build\bin\Release64\LiteStart.exe" -selftest
if %errorlevel% neq 0 (echo LiteStart self-check failed: %errorlevel% & exit /b 1)
call "%~dp0apps\litesnip\build.cmd" || (echo LiteSnip build failed & exit /b 1)
call "%~dp0apps\litebar\build.bat" || (echo LiteBar build failed & exit /b 1)
rem The Hub is WinUI 3 (C++/WinRT), built with MSBuild from any Visual Studio or Build Tools with C++.
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
set "MSBUILD="
for /f "usebackq delims=" %%m in (`"%VSWHERE%" -latest -products * -find MSBuild\**\Bin\MSBuild.exe`) do if not defined MSBUILD set "MSBUILD=%%m"
if not defined MSBUILD (echo MSBuild not found & exit /b 1)
"%MSBUILD%" "%~dp0hub\LiteShellHub.vcxproj" -restore -p:Configuration=Release -p:Platform=x64 -v:m -nologo || (echo Hub build failed & exit /b 1)
rem Laid out like the install. Every process is <folder>\LiteShell.exe so Task Manager shows one
rem LiteShell group; each keeps its own description (LiteStart, LiteSnip...) for its row.
set "DIST=%~dp0out\LiteShell"
if exist "%DIST%" rmdir /s /q "%DIST%"
mkdir "%DIST%\LiteStart" "%DIST%\LiteSnip" "%DIST%\LiteBar"
copy /y "%~dp0apps\litesnip\out\Lited.exe" "%DIST%\LiteShell.exe" >nul || (echo could not copy Lited & exit /b 1)
copy /y "%~dp0apps\litesnip\out\LiteSnip.exe" "%DIST%\LiteSnip\LiteShell.exe" >nul || (echo could not copy LiteSnip & exit /b 1)
copy /y "%~dp0apps\litestart\src\build\bin\Release64\LiteStart.exe" "%DIST%\LiteStart\LiteShell.exe" >nul || (echo could not copy LiteStart & exit /b 1)
copy /y "%~dp0apps\litestart\src\build\bin\Release64\LiteHook.dll" "%DIST%\LiteStart\" >nul || (echo could not copy LiteHook & exit /b 1)
copy /y "%~dp0apps\litebar\TaskbarLite.exe" "%DIST%\LiteBar\LiteShell.exe" >nul || (echo could not copy LiteBar & exit /b 1)
copy /y "%~dp0apps\litebar\TaskbarLiteTap.dll" "%DIST%\LiteBar\" >nul || (echo could not copy the LiteBar DLL & exit /b 1)
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0hub\stage.ps1" -Dest "%DIST%\Hub" || (echo could not copy the Hub & exit /b 1)
call "%~dp0installer\build.cmd" "%DIST%" || (echo installer build failed & exit /b 1)
echo.
echo LiteShell: %DIST%
echo Installer: %~dp0out\LiteShellSetup.exe
echo ALL_BUILD_OK
