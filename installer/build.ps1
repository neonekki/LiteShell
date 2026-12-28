# Builds out\LiteShellSetup.exe with Inno Setup from the staged folder -Dist, stamped with the suite version
# from version.h. For the release it adds the same file as out\NeonToolsSetup.exe, the name the updater of
# NeonTools 0.11.1 looks for, and out\SHA256SUMS.txt. The root build.ps1 calls this; build.cmd has built the helper by then.
param(
    [Parameter(Mandatory = $true)][string]$Dist,
    [string]$Helper,
    [string]$OutDir
)
$ErrorActionPreference = 'Stop'
$here = Split-Path -Parent $MyInvocation.MyCommand.Path   # $PSScriptRoot is empty in Windows PowerShell 5.1 param defaults
if (-not $Helper) { $Helper = Join-Path $here 'build\LiteShellSetupHelper.exe' }
if (-not $OutDir) { $OutDir = Join-Path $here '..\out' }

$versionH = Get-Content -Raw (Join-Path $here 'version.h')
$version = [regex]::Match($versionH, 'VERSION_STR "([^"]+)"').Groups[1].Value
$fileVersion = ('MAJOR', 'MINOR', 'PATCH', 'BUILD' | ForEach-Object { [regex]::Match($versionH, "VERSION_$_ (\d+)").Groups[1].Value }) -join '.'

# ISCC.exe: on PATH, or where the Inno Setup 6 installer put it (per user or for all users).
$iscc = (Get-Command ISCC.exe -ErrorAction SilentlyContinue).Source
if (-not $iscc) {
    foreach ($key in 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Uninstall\Inno Setup 6_is1',
                     'HKLM:\Software\WOW6432Node\Microsoft\Windows\CurrentVersion\Uninstall\Inno Setup 6_is1',
                     'HKLM:\Software\Microsoft\Windows\CurrentVersion\Uninstall\Inno Setup 6_is1') {
        $loc = (Get-ItemProperty $key -ErrorAction SilentlyContinue).InstallLocation
        if ($loc -and (Test-Path (Join-Path $loc 'ISCC.exe'))) { $iscc = Join-Path $loc 'ISCC.exe'; break }
    }
}
if (-not $iscc) { throw 'ISCC.exe not found. Install Inno Setup 6.7 or newer (winget install JRSoftware.InnoSetup).' }

function Hash([string]$rel) {
    $f = Join-Path $Dist $rel
    if (Test-Path $f) { (Get-FileHash $f -Algorithm SHA256).Hash } else { '' }
}

$dist = (Resolve-Path $Dist).Path
$out = [IO.Path]::GetFullPath($OutDir)
& $iscc /Qp "/DAppVersion=$version" "/DFileVersion=$fileVersion" "/DSourceDir=$dist" "/DHelperExe=$((Resolve-Path $Helper).Path)" "/DOutputDir=$out" `
    "/DHookHash=$(Hash 'LiteStart\LiteHook.dll')" "/DTapHash=$(Hash 'LiteBar\TaskbarLiteTap.dll')" (Join-Path $here 'LiteShell.iss')
if ($LASTEXITCODE) { throw "ISCC failed with exit code $LASTEXITCODE" }

$setup = Join-Path $out 'LiteShellSetup.exe'
Copy-Item $setup (Join-Path $out 'NeonToolsSetup.exe') -Force
$sha = (Get-FileHash $setup -Algorithm SHA256).Hash.ToLower()
Set-Content (Join-Path $out 'SHA256SUMS.txt') "$sha  LiteShellSetup.exe", "$sha  NeonToolsSetup.exe" -Encoding ascii
Write-Host "LiteShellSetup.exe $version, $((Get-Item $setup).Length) bytes"
