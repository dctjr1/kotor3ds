#!/usr/bin/env bash
# build_personal_cia.sh — Cooks your own local KotOR Steam files directly into
# RomFS and packages a single self-contained HOME Menu .cia (zero external SD folders needed).
#
# Usage:
#   ./scripts/build_personal_cia.sh "/path/to/swkotor" [output.cia] [module1 module2 ...]
#   (Pass "ALL" as module1 to cook every .rim module in your KotOR installation!)
set -euo pipefail

if [[ $# -lt 1 ]]; then
    echo "Usage: $0 <kotor_steam_dir> [output.cia] [module1 module2 ... | ALL]"
    exit 1
fi

GAME_DIR="$1"
OUT_CIA="${2:-kotor3ds_full.cia}"
shift $(( $# >= 2 ? 2 : 1 ))

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
WORK_ROMFS="${ROOT_DIR}/build-personal-romfs"
rm -rf "${WORK_ROMFS}"
mkdir -p "${WORK_ROMFS}/cooked"

echo "=== [1/4] Building Host Asset Cooker ==="
cmake -S "${ROOT_DIR}" -B "${ROOT_DIR}/build-host" -GNinja -DCMAKE_BUILD_TYPE=Release
cmake --build "${ROOT_DIR}/build-host"

if [[ $# -eq 0 ]]; then
    MODULES=("end_m01aa" "end_m01ab" "tar_m02aa")
elif [[ "$1" == "ALL" ]]; then
    mapfile -t MODULES < <(find "${GAME_DIR}" -iname "*.rim" | sed -E 's|.*/||; s|\.[rR][iI][mM]$||' | grep -iv '_s$' | grep -iv 'dx$' | sort -u)
else
    MODULES=("$@")
fi

echo "=== [2/4] Cooking ${#MODULES[@]} KotOR Module(s) into CIA RomFS ==="
for mod in "${MODULES[@]}"; do
    "${ROOT_DIR}/build-host/kotor3ds_cook" cook-module "${GAME_DIR}" "${mod}" "${WORK_ROMFS}/cooked/${mod}" || true
done

echo "=== [3/4] Cross-Compiling New 3DS Engine ==="
if [[ -n "${DEVKITPRO:-}" && -f "${DEVKITPRO}/cmake/3DS.cmake" ]]; then
    cmake -S "${ROOT_DIR}" -B "${ROOT_DIR}/build-3ds" -GNinja \
        -DCMAKE_TOOLCHAIN_FILE="${DEVKITPRO}/cmake/3DS.cmake" -DCMAKE_BUILD_TYPE=Release
    cmake --build "${ROOT_DIR}/build-3ds"
    "${DEVKITPRO}/devkitARM/bin/arm-none-eabi-strip" -o "${ROOT_DIR}/build-3ds/kotor3ds_stripped.elf" "${ROOT_DIR}/build-3ds/kotor3ds.elf"
else
    docker run --rm -u "$(id -u):$(id -g)" -v "${ROOT_DIR}:/workspace" -w /workspace devkitpro/devkitarm:latest \
        bash -c 'cmake -S /workspace -B /workspace/build-3ds -DCMAKE_TOOLCHAIN_FILE=/opt/devkitpro/cmake/3DS.cmake -DCMAKE_BUILD_TYPE=Release && cmake --build /workspace/build-3ds -j$(nproc) && /opt/devkitpro/devkitARM/bin/arm-none-eabi-strip -o /workspace/build-3ds/kotor3ds_stripped.elf /workspace/build-3ds/kotor3ds.elf'
fi

echo "=== [4/4] Packaging Self-Contained HOME Menu CIA (${OUT_CIA}) ==="
TOOLS_DIR="${ROOT_DIR}/build-host/cia-tools"
if [[ ! -x "${TOOLS_DIR}/makerom" ]]; then
    mkdir -p "${TOOLS_DIR}"
    curl -sSL -o "${TOOLS_DIR}/makerom.zip" https://github.com/3DSGuy/Project_CTR/releases/download/makerom-v0.19.0/makerom-v0.19.0-ubuntu_x86_64.zip
    curl -sSL -o "${TOOLS_DIR}/bannertool.tar.gz" https://github.com/carstene1ns/3ds-bannertool/releases/download/1.2.3/bannertool-1.2.3-linux.tar.gz
    unzip -oq "${TOOLS_DIR}/makerom.zip" -d "${TOOLS_DIR}"
    tar -xzf "${TOOLS_DIR}/bannertool.tar.gz" -C "${TOOLS_DIR}"
    chmod +x "${TOOLS_DIR}/makerom" "${TOOLS_DIR}/bannertool-1.2.3-linux/bannertool"
fi

python3 "${ROOT_DIR}/scripts/make_cia_assets.py" "${ROOT_DIR}/build-3ds/cia_assets"
"${TOOLS_DIR}/bannertool-1.2.3-linux/bannertool" makebanner \
    -i "${ROOT_DIR}/build-3ds/cia_assets/banner.png" \
    -a "${ROOT_DIR}/build-3ds/cia_assets/jingle.wav" \
    -o "${ROOT_DIR}/build-3ds/kotor3ds.bnr"
"${TOOLS_DIR}/bannertool-1.2.3-linux/bannertool" makesmdh \
    -s "KotOR N3DS" \
    -l "Knights of the Old Republic (Odyssey)" \
    -p "kotor3ds" \
    -i "${ROOT_DIR}/build-3ds/cia_assets/icon.png" \
    -f visible,allow3d,recordusage,new3ds \
    -r regionfree \
    -o "${ROOT_DIR}/build-3ds/kotor3ds_cia.smdh"

"${TOOLS_DIR}/makerom" -f cia \
    -o "${OUT_CIA}" \
    -rsf "${ROOT_DIR}/packaging/cia.rsf" \
    -target t -exefslogo \
    -elf "${ROOT_DIR}/build-3ds/kotor3ds_stripped.elf" \
    -icon "${ROOT_DIR}/build-3ds/kotor3ds_cia.smdh" \
    -banner "${ROOT_DIR}/build-3ds/kotor3ds.bnr" \
    -DAPP_ROMFS="${WORK_ROMFS}"

ls -lh "${OUT_CIA}"
echo "Success! Serve over local Wi-Fi with FBI QR code via: python3 scripts/serve_qr.py ${OUT_CIA}"
