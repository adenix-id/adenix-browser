#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BIN="${ROOT_DIR}/build-linux/bin/AdenixBrowser"

if [[ ! -x "${BIN}" ]]; then
    echo "Binary belum ada, menjalankan build_linux.sh terlebih dahulu..."
    "${ROOT_DIR}/scripts/build_linux.sh" Release
fi

exec "${BIN}" "$@"
