#!/usr/bin/env bash
# =============================================================================
# TERRA SCALE (Small Earth v2.4) — macOS Apple Silicon (Metal SM6) One-Click Bootstrap
# Default Mode: 4K_UNDECIMATED_DIRECT (23 Lossless 4K Scans + Canopy Trees + 3x 4K 16-bit PBR Terrain Surfaces)
# Usage:
#   ./Tools/bootstrap_mac.sh                 # Build Editor + Pull 4K Scans & Surfaces + Bind Substrate + Run 6 Gates
#   ./Tools/bootstrap_mac.sh --with-game     # Also compile standalone Game Target (WITH_EDITOR=0)
#   ./Tools/bootstrap_mac.sh --rebuild-maps  # Force regenerate L_WS01_VerticalSlice & L_Dev_Sandbox
# =============================================================================
set -euo pipefail

PROJECT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
UPROJECT="${PROJECT_DIR}/terrascale.uproject"

UE_ROOT="${UE_ROOT:-/Users/Shared/Epic Games/UE_5.9}"
if [[ ! -d "${UE_ROOT}" ]]; then
  echo "[ERROR] UE 5.9 not found at '${UE_ROOT}'. Export UE_ROOT=/path/to/UE_5.9 and re-run." >&2
  exit 1
fi

BUILD_SH="${UE_ROOT}/Engine/Build/BatchFiles/Mac/Build.sh"
EDITOR_CMD="${UE_ROOT}/Engine/Binaries/Mac/UnrealEditor-Cmd"

WITH_GAME=0
export TERRA_REBUILD_MAPS="${TERRA_REBUILD_MAPS:-0}"
for arg in "$@"; do
  case "$arg" in
    --with-game) WITH_GAME=1 ;;
    --rebuild-maps) export TERRA_REBUILD_MAPS=1 ;;
  esac
done

echo "==> [1/4] Compiling terrascaleEditor (Mac Development, Metal SM6)..."
# Guard against Unreal Editor saving .uproject as UTF-16LE BOM (which DotNet UBT JsonReader rejects)
python3 -c '
import sys
p = sys.argv[1]
raw = open(p, "rb").read()
if raw[:2] in (b"\xff\xfe", b"\xfe\xff") or raw[:3] == b"\xef\xbb\xbf":
    txt = raw.decode("utf-16") if raw[:2] in (b"\xff\xfe", b"\xfe\xff") else raw.decode("utf-8-sig")
    open(p, "wb").write(txt.replace("\u2014", "--").encode("utf-8"))
' "${UPROJECT}"
"${BUILD_SH}" terrascaleEditor Mac Development -Project="${UPROJECT}" -WaitMutex

if [[ "${WITH_GAME}" -eq 1 ]]; then
  echo "==> [1b/4] Compiling standalone Game Target terrascale (Mac Development, WITH_EDITOR=0)..."
  # Strip any macOS iCloud/Finder xattrs on Binaries/ before Xcode post-build codesign
  xattr -cr "${PROJECT_DIR}/Binaries" "${PROJECT_DIR}/Intermediate" 2>/dev/null || true
  "${BUILD_SH}" terrascale Mac Development -Project="${UPROJECT}" -WaitMutex
fi

echo "==> [2/4] Pulling 23 Lossless 4K Real-Scan Specimens + Canopy Trees + 4K 16-bit Terrain Surfaces (Default 4K Mode)..."
"${EDITOR_CMD}" "${UPROJECT}" -run=pythonscript -script="${PROJECT_DIR}/Tools/UE5/ue5_remote_pull.py" -unattended -nop4 -nosplash -NullRHI

echo "==> [3/4] Authoring/Binding 7 Master Substrate Materials (4K Alpha Cutout + Nanite Terrain Tessellation) & Maps..."
"${EDITOR_CMD}" "${UPROJECT}" -run=pythonscript -script="${PROJECT_DIR}/Tools/UE5/build_ws01_world.py" -AllowCommandletRendering -unattended -nop4 -nosplash

echo "==> [4/4] Running 6-Gate Headless UE Automation Suite (TerraScale.Gate1..Gate4, Gate4b, Gate5)..."
"${EDITOR_CMD}" "${UPROJECT}" -ExecCmds="Automation RunTests TerraScale.Gate; Quit" -unattended -nop4 -nosplash -NullRHI

echo ""
echo "[SUCCESS] TERRA SCALE (Small Earth v2.4 — Default 4K Ground-Truth) macOS bootstrap complete!"
echo "  - Ledger : ${PROJECT_DIR}/Saved/RemotePullLedger.json"
echo "  - Report : ${PROJECT_DIR}/Saved/Reports/WS01_Verification_Report.md"
