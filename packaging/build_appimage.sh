#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD_DIR="${ROOT_DIR}/build-linux"
BIN="${BUILD_DIR}/bin/AdenixBrowser"
VERSION="1.3.31"
ARCH="$(uname -m)"
APPDIR="${BUILD_DIR}/AppDir"
OUT_DIR="${ROOT_DIR}/dist"

if [[ ! -x "${BIN}" ]]; then
    "${ROOT_DIR}/scripts/build_linux.sh" Release
fi

rm -rf "${APPDIR}"
mkdir -p "${APPDIR}/usr/bin"
mkdir -p "${APPDIR}/usr/share/adenix-browser/resources"
mkdir -p "${APPDIR}/usr/share/applications"
mkdir -p "${APPDIR}/usr/share/icons/hicolor/256x256/apps"
mkdir -p "${OUT_DIR}"

cp "${BIN}" "${APPDIR}/usr/bin/adenix-browser"
strip --strip-unneeded "${APPDIR}/usr/bin/adenix-browser" || true
chmod 0755 "${APPDIR}/usr/bin/adenix-browser"
cp -r "${ROOT_DIR}/resources/." "${APPDIR}/usr/share/adenix-browser/resources/"
cp "${ROOT_DIR}/resources/icons/adenix_logo.png" "${APPDIR}/usr/share/icons/hicolor/256x256/apps/adenix-browser.png"
cp "${ROOT_DIR}/resources/icons/adenix_logo.png" "${APPDIR}/adenix-browser.png"
cp "${ROOT_DIR}/packaging/adenix-browser.desktop" "${APPDIR}/adenix-browser.desktop"
cp "${ROOT_DIR}/packaging/adenix-browser.desktop" "${APPDIR}/usr/share/applications/adenix-browser.desktop"

cat > "${APPDIR}/AppRun" <<'EOF'
#!/usr/bin/env bash
HERE="$(dirname "$(readlink -f "${0}")")"
export ADENIX_RESOURCES_DIR="${HERE}/usr/share/adenix-browser/resources"
exec "${HERE}/usr/bin/adenix-browser" "$@"
EOF
chmod 0755 "${APPDIR}/AppRun"

if command -v appimagetool >/dev/null 2>&1; then
    ARCH="${ARCH}" appimagetool "${APPDIR}" "${OUT_DIR}/AdenixBrowser-${VERSION}-${ARCH}.AppImage"
    echo "==> Created AppImage: ${OUT_DIR}/AdenixBrowser-${VERSION}-${ARCH}.AppImage"
else
    echo "==> AppDir staged at ${APPDIR} (install appimagetool to pack .AppImage)"
fi
