#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD_TYPE="${1:-Release}"
BUILD_DIR="${ROOT_DIR}/build-linux"

echo "==> Configuring Adenix Browser (Linux ${BUILD_TYPE})..."
cmake -S "${ROOT_DIR}" -B "${BUILD_DIR}" -G Ninja -DCMAKE_BUILD_TYPE="${BUILD_TYPE}"

if [[ -f "${BUILD_DIR}/compile_commands.json" ]]; then
  cp "${BUILD_DIR}/compile_commands.json" "${ROOT_DIR}/compile_commands.json"
fi

echo "==> Building AdenixBrowser & AdenixBrowserTests..."
cmake --build "${BUILD_DIR}" -j"$(nproc)"

echo "==> Running Linux Test Suite..."
"${BUILD_DIR}/bin/AdenixBrowserTests"

echo "==> Build succeeded: ${BUILD_DIR}/bin/AdenixBrowser"
