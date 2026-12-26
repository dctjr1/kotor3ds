#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"

echo "=== [1/4] Building Host Asset Cooker & Unit Tests ==="
cmake -S "${ROOT_DIR}" -B "${ROOT_DIR}/build-host" -GNinja -DCMAKE_BUILD_TYPE=Release
cmake --build "${ROOT_DIR}/build-host"

echo "=== [2/4] Running Odyssey Archive / TPC / MDL / Swizzle Unit Tests ==="
ctest --test-dir "${ROOT_DIR}/build-host" --output-on-failure

echo "=== [3/4] Generating Clean-Room Demo Cruiser Module into romfs/demo ==="
mkdir -p "${ROOT_DIR}/romfs/demo"
"${ROOT_DIR}/build-host/kotor3ds_cook" gen-demo "${ROOT_DIR}/romfs/demo"

echo "=== [4/4] Cross-Compiling New 3DS Target (kotor3ds.3dsx) ==="
if [[ -n "${DEVKITPRO:-}" && -f "${DEVKITPRO}/cmake/3DS.cmake" ]]; then
    cmake -S "${ROOT_DIR}" -B "${ROOT_DIR}/build-3ds" -GNinja \
        -DCMAKE_TOOLCHAIN_FILE="${DEVKITPRO}/cmake/3DS.cmake" \
        -DCMAKE_BUILD_TYPE=Release
    cmake --build "${ROOT_DIR}/build-3ds"
elif command -v docker >/dev/null 2>&1; then
    docker run --rm -u "$(id -u):$(id -g)" \
        -v "${ROOT_DIR}:/workspace" \
        -w /workspace \
        devkitpro/devkitarm:latest \
        bash -c 'cmake -S /workspace -B /workspace/build-3ds -DCMAKE_TOOLCHAIN_FILE=/opt/devkitpro/cmake/3DS.cmake -DCMAKE_BUILD_TYPE=Release && cmake --build /workspace/build-3ds -j$(nproc)'
else
    echo "WARNING: Neither local DEVKITPRO nor Docker devkitpro/devkitarm found. Skipping .3dsx build."
    exit 0
fi

echo "=== Build Complete ==="
ls -lh "${ROOT_DIR}/build-host/kotor3ds_cook" "${ROOT_DIR}/build-3ds/kotor3ds.3dsx" "${ROOT_DIR}/build-3ds/kotor3ds.smdh"
