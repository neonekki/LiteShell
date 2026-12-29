# Builds and tests every app side by side, lays them out like the install in out\LiteShell and packs setup.
# build.cmd calls this with the C++ tools on PATH. Each part writes its own log: out\logs\<part>.log.
$ErrorActionPreference = 'Stop'
$root = $PSScriptRoot
$out = "$root\out"
$start = "$root\apps\litestart\src\Src\LiteStart"
$startBin = "$root\apps\litestart\src\build\bin\Release64"
$tests = "$out\tests"
foreach ($d in 'LiteShell', 'logs', 'symbols', 'tests') {
    if (Test-Path "$out\$d") { Remove-Item "$out\$d" -Recurse -Force }
    New-Item -ItemType Directory "$out\$d" | Out-Null
}

$running = @()
function Start-Part([string]$name, [string]$dir, [string[]]$commands) {
    $file = "$out\logs\$name.cmd"
    Set-Content $file (@('@echo off', "cd /d `"$dir`"") + ($commands | ForEach-Object { "$_ || exit /b 1" })) -Encoding oem
    $p = Start-Process cmd -ArgumentList "/s /c `"`"$file`" > `"$out\logs\$name.log`" 2>&1`"" -NoNewWindow -PassThru
    $null = $p.Handle   # without it ExitCode stays empty
    $script:running += [pscustomobject]@{ Name = $name; Process = $p; Clock = [Diagnostics.Stopwatch]::StartNew() }
}

# The Hub first: it has its own compiler settings in LiteShellHub.vcxproj, the others get theirs from here.
Start-Part Hub "$root\hub" 'msbuild LiteShellHub.vcxproj -restore -p:Configuration=Release -p:Platform=x64 -v:m -nologo'

# cl and link read these. Symbols, which are not shipped, and /Brepro: the same source gives the same DLLs, so an
# update leaves the ones explorer holds alone. Every program loads its DLLs from System32 only.
$env:_CL_ = '/Z7'
$env:_LINK_ = '/DEBUG /INCREMENTAL:NO /OPT:REF /OPT:ICF /PDBALTPATH:%_PDB% /Brepro /DEPENDENTLOADFLAG:0x800'
$ini = "$root\libs\litelib\ini.cpp"
$cl = "cl /nologo /EHsc /DUNICODE /D_UNICODE /I`"$root\libs\litelib`""
Start-Part LiteStart $start @(
    'call .\build.cmd'
    "start `"`" /wait `"$startBin\LiteStart.exe`" -selftest"   # its exit code is the number of failed checks
    "$cl /std:c++20 /DSHGetKnownFolderPath=TestKnownFolder /Ithird_party /Fo`"$tests\\`" /Fe`"$tests\prefs_test.exe`" tests\prefs_test.cpp prefs.cpp `"$ini`" ole32.lib"
    "`"$tests\prefs_test.exe`" `"$tests\prefs`""
    "$cl /std:c++20 /Fo`"$tests\\`" /Fe`"$tests\hook_test.exe`" tests\hook_test.cpp user32.lib /link /NOIMPLIB /NOEXP"
    "mkdir `"$tests\hook`""
    "`"$tests\hook_test.exe`" `"$tests\hook`""
)
Start-Part Lited "$root\lited" 'call .\build.cmd'
Start-Part LiteSnip "$root\apps\litesnip" 'call .\build.cmd'
Start-Part LiteBar "$root\apps\litebar" @(
    'call .\build.bat'
    "$cl /utf-8 /std:c++17 /Fo`"$tests\\`" /Fe`"$tests\settings_test.exe`" tests\settings_test.cpp `"$ini`" user32.lib advapi32.lib"
    "`"$tests\settings_test.exe`""
)
Start-Part Setup "$root\installer" 'call .\build.cmd'

$failed = @()
while ($running) {
    Start-Sleep -Milliseconds 200
    foreach ($part in @($running | Where-Object { $_.Process.HasExited })) {
        $running = @($running | Where-Object { $_ -ne $part })
        $ok = $part.Process.ExitCode -eq 0
        Write-Host ('{0,-10} {1} in {2:n0} s' -f $part.Name, $(if ($ok) { 'built' } else { 'FAILED' }), $part.Clock.Elapsed.TotalSeconds)
        if ($ok) { continue }
        $failed += $part.Name
        $log = "$out\logs\$($part.Name).log"
        $errors = @(Select-String $log -Pattern '\berror\b.*:|^FAIL' | Select-Object -First 30 | ForEach-Object Line)
        $(if ($errors) { $errors } else { Get-Content $log -Tail 30 }) | ForEach-Object { Write-Host "  $_" }
        Write-Host "  The whole log: $log"
    }
}
if ($failed) { Write-Host "Failed: $($failed -join ', ')"; exit 1 }

# Laid out like the install. Every process is <folder>\LiteShell.exe so Task Manager shows one LiteShell group;
# each keeps its own description (LiteStart, LiteSnip...) for its row.
$dist = "$out\LiteShell"
$lited = "$root\lited\out"
$snip = "$root\apps\litesnip\out"
$bar = "$root\apps\litebar"
New-Item -ItemType Directory "$dist\LiteStart", "$dist\LiteSnip", "$dist\LiteBar" | Out-Null
Copy-Item "$lited\Lited.exe" "$dist\LiteShell.exe"
Copy-Item "$snip\LiteSnip.exe" "$dist\LiteSnip\LiteShell.exe"
Copy-Item "$startBin\LiteStart.exe" "$dist\LiteStart\LiteShell.exe"
Copy-Item "$startBin\LiteHook.dll" "$dist\LiteStart"
Copy-Item "$bar\TaskbarLite.exe" "$dist\LiteBar\LiteShell.exe"
Copy-Item "$bar\TaskbarLiteTap.dll" "$dist\LiteBar"
& "$root\hub\stage.ps1" -Dest "$dist\Hub"

# For crash dumps of exactly these files. Never shipped.
Copy-Item "$startBin\LiteStart.pdb", "$startBin\LiteHook.pdb", "$snip\LiteSnip.pdb", "$lited\Lited.pdb", "$bar\TaskbarLite.pdb",
    "$bar\TaskbarLiteTap.pdb", "$root\installer\build\LiteShellSetupHelper.pdb", "$root\hub\x64\Release\LiteShell.pdb" "$out\symbols"

& "$root\installer\build.ps1" -Dist $dist
Write-Host "`nLiteShell: $dist`nInstaller: $out\LiteShellSetup.exe`nALL_BUILD_OK"
