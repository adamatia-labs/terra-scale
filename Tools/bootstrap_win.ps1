<#
.SYNOPSIS
  TERRA SCALE (Small Earth v2.4) — Windows 11 (MSVC / DX12 SM6 / UE 5.9) One-Click Bootstrap
  Default Mode: 4K_UNDECIMATED_DIRECT (23 Lossless 4K Scans + Canopy Trees + 3x 4K 16-bit PBR Terrain Surfaces)
.USAGE
  .\Tools\bootstrap_win.ps1
  .\Tools\bootstrap_win.ps1 -WithGame
  .\Tools\bootstrap_win.ps1 -RebuildMaps
#>
param(
    [switch]$WithGame,
    [switch]$RebuildMaps,
    [string]$UeRoot = $env:UE_ROOT
)

$ErrorActionPreference = "Stop"
$ProjectDir = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
$UProject = Join-Path $ProjectDir "terrascale.uproject"

function Resolve-Ue59Root {
    param([string]$Candidate)
    if ($Candidate -and (Test-Path (Join-Path $Candidate "Engine\Build\BatchFiles\Build.bat"))) {
        return $Candidate
    }

    $StandardPaths = @(
        "C:\Program Files\Epic Games\UE_5.9",
        "D:\Program Files\Epic Games\UE_5.9",
        "D:\Epic Games\UE_5.9",
        "E:\Epic Games\UE_5.9"
    )
    foreach ($P in $StandardPaths) {
        if (Test-Path (Join-Path $P "Engine\Build\BatchFiles\Build.bat")) {
            return $P
        }
    }

    $RegKey = "HKLM:\SOFTWARE\EpicGames\Unreal Engine\5.9"
    if (Test-Path $RegKey) {
        $RegDir = (Get-ItemProperty -Path $RegKey -ErrorAction SilentlyContinue).InstalledDirectory
        if ($RegDir -and (Test-Path (Join-Path $RegDir "Engine\Build\BatchFiles\Build.bat"))) {
            return $RegDir
        }
    }

    $LauncherDat = "C:\ProgramData\Epic\UnrealEngineLauncher\LauncherInstalled.dat"
    if (Test-Path $LauncherDat) {
        $Json = Get-Content $LauncherDat -Raw | ConvertFrom-Json
        foreach ($App in $Json.InstallationList) {
            if ($App.AppName -eq "UE_5.9" -and (Test-Path (Join-Path $App.InstallLocation "Engine\Build\BatchFiles\Build.bat"))) {
                return $App.InstallLocation
            }
        }
    }

    throw "Unreal Engine 5.9 installation not found. Set `$env:UE_ROOT = 'C:\Path\To\UE_5.9' and re-run."
}

$ResolvedUe = Resolve-Ue59Root -Candidate $UeRoot
$BuildBat = Join-Path $ResolvedUe "Engine\Build\BatchFiles\Build.bat"
$EditorCmd = Join-Path $ResolvedUe "Engine\Binaries\Win64\UnrealEditor-Cmd.exe"
$PullPy = Join-Path $ProjectDir "Tools\UE5\ue5_remote_pull.py"
$BuildWorldPy = Join-Path $ProjectDir "Tools\UE5\build_ws01_world.py"

Write-Host "==> Detected UE 5.9 at: $ResolvedUe" -ForegroundColor Cyan

if ($RebuildMaps) {
    $env:TERRA_REBUILD_MAPS = "1"
}

Write-Host "==> [1/4] Compiling terrascaleEditor (Win64 Development, DX12 SM6)..." -ForegroundColor Cyan
# Guard against Unreal Editor saving .uproject as UTF-16LE BOM (which DotNet UBT JsonReader rejects)
$RawBytes = [System.IO.File]::ReadAllBytes($UProject)
if ($RawBytes.Length -ge 2 -and (($RawBytes[0] -eq 0xFF -and $RawBytes[1] -eq 0xFE) -or ($RawBytes[0] -eq 0xFE -and $RawBytes[1] -eq 0xFF))) {
    $Decoded = [System.Text.Encoding]::Unicode.GetString($RawBytes) -replace "\u2014", "--"
    [System.IO.File]::WriteAllText($UProject, $Decoded, (New-Object System.Text.UTF8Encoding($false)))
}
& $BuildBat terrascaleEditor Win64 Development "-Project=$UProject" -WaitMutex
if ($LASTEXITCODE -ne 0) { throw "terrascaleEditor Win64 build failed ($LASTEXITCODE)" }

if ($WithGame) {
    Write-Host "==> [1b/4] Compiling standalone Game Target terrascale (Win64 Development, WITH_EDITOR=0)..." -ForegroundColor Cyan
    & $BuildBat terrascale Win64 Development "-Project=$UProject" -WaitMutex
    if ($LASTEXITCODE -ne 0) { throw "terrascale standalone Win64 build failed ($LASTEXITCODE)" }
}

Write-Host "==> [2/4] Pulling 23 Lossless 4K Real-Scan Specimens + Canopy Trees + 4K 16-bit Terrain Surfaces (Default 4K Mode)..." -ForegroundColor Cyan
& $EditorCmd $UProject -run=pythonscript "-script=$PullPy" -unattended -nop4 -nosplash -NullRHI
if ($LASTEXITCODE -ne 0) { throw "ue5_remote_pull.py failed ($LASTEXITCODE)" }

Write-Host "==> [3/4] Authoring/Binding 7 Master Substrate Materials (4K Alpha Cutout + Nanite Terrain Tessellation) & Maps..." -ForegroundColor Cyan
& $EditorCmd $UProject -run=pythonscript "-script=$BuildWorldPy" -AllowCommandletRendering -unattended -nop4 -nosplash
if ($LASTEXITCODE -ne 0) { throw "build_ws01_world.py failed ($LASTEXITCODE)" }

Write-Host "==> [4/4] Running 6-Gate Headless UE Automation Suite (TerraScale.Gate1..Gate4, Gate4b, Gate5)..." -ForegroundColor Cyan
& $EditorCmd $UProject -ExecCmds="Automation RunTests TerraScale.Gate; Quit" -unattended -nop4 -nosplash -NullRHI
if ($LASTEXITCODE -ne 0) { throw "Automation Gate Suite failed ($LASTEXITCODE)" }

Write-Host ""
Write-Host "[SUCCESS] TERRA SCALE (Small Earth v2.4 — Default 4K Ground-Truth) Windows Win64 bootstrap complete!" -ForegroundColor Green
Write-Host "  - Open in Editor : $UProject"
Write-Host "  - Ledger         : $(Join-Path $ProjectDir 'Saved\RemotePullLedger.json')"
Write-Host "  - 6-Gate Report  : $(Join-Path $ProjectDir 'Saved\Reports\WS01_Verification_Report.md')"
