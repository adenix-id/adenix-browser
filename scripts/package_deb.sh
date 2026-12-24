#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD_DIR="${ROOT_DIR}/build-linux"
BIN="${BUILD_DIR}/bin/AdenixBrowser"
VERSION="1.3.47"
ARCH="$(dpkg --print-architecture 2>/dev/null || echo amd64)"
PKG_NAME="adenix-browser"
STAGE_DIR="${BUILD_DIR}/deb-stage/${PKG_NAME}_${VERSION}_${ARCH}"
OUT_DIR="${ROOT_DIR}/dist"
OUT_DEB="${OUT_DIR}/${PKG_NAME}_${VERSION}_${ARCH}.deb"

if [[ ! -x "${BIN}" ]]; then
    "${ROOT_DIR}/scripts/build_linux.sh" Release
fi

rm -rf "${STAGE_DIR}"
mkdir -p "${STAGE_DIR}/DEBIAN"
mkdir -p "${STAGE_DIR}/usr/bin"
mkdir -p "${STAGE_DIR}/usr/share/adenix-browser/resources"
mkdir -p "${STAGE_DIR}/usr/share/applications"
mkdir -p "${STAGE_DIR}/usr/share/icons/hicolor/256x256/apps"
mkdir -p "${OUT_DIR}"

# Copy binary & strip debug symbols for lean package size
cp "${BIN}" "${STAGE_DIR}/usr/bin/adenix-browser"
strip --strip-unneeded "${STAGE_DIR}/usr/bin/adenix-browser" || true
chmod 0755 "${STAGE_DIR}/usr/bin/adenix-browser"

# Copy runtime resources
cp -r "${ROOT_DIR}/resources/." "${STAGE_DIR}/usr/share/adenix-browser/resources/"

# Copy application icon
cp "${ROOT_DIR}/resources/icons/adenix_logo.png" "${STAGE_DIR}/usr/share/icons/hicolor/256x256/apps/adenix-browser.png"

# Install .desktop launcher
cp "${ROOT_DIR}/packaging/adenix-browser.desktop" "${STAGE_DIR}/usr/share/applications/adenix-browser.desktop"
chmod 0644 "${STAGE_DIR}/usr/share/applications/adenix-browser.desktop"

INSTALLED_SIZE="$(du -sk "${STAGE_DIR}/usr" | awk '{print $1}')"

cat > "${STAGE_DIR}/DEBIAN/control" <<EOF
Package: ${PKG_NAME}
Version: ${VERSION}
Section: web
Priority: optional
Architecture: ${ARCH}
Installed-Size: ${INSTALLED_SIZE}
Maintainer: Adenix <support@adenix.biz.id>
Homepage: https://adenix.biz.id
Depends: libgtk-3-0t64 | libgtk-3-0, libwebkit2gtk-4.1-0, libssl3t64 | libssl3, libcairo2, libsqlite3-0, libstdc++6, xdg-utils
Recommends: tor
Description: Adenix Browser - Native Low-RAM Desktop Web Browser
 Adenix Browser is a high-performance, low-RAM native desktop web browser
 built in modern C++20 with GTK3 and WebKitGTK 4.1.
 Features include smart tab hibernation, Adenix Shields ad/tracker blocker,
 multi-profile management with password lock, AES-256-GCM password vault,
 Tor Onion routing, Secure DNS/VPN management, Viewport Studio, in-page
 Google Translate, 6 UI layout styles, 6 color palettes, vertical tabs,
 interactive full-page scroll-and-stitch capture, WA Privacy Blur, and
 built-in multi-segment accelerated downloads with NexaFetch integration.
EOF
chmod 0644 "${STAGE_DIR}/DEBIAN/control"

cat > "${STAGE_DIR}/DEBIAN/postinst" <<'EOF'
#!/usr/bin/env bash
set -e
if command -v update-desktop-database >/dev/null 2>&1; then
    update-desktop-database -q /usr/share/applications || true
fi
if command -v gtk-update-icon-cache >/dev/null 2>&1; then
    gtk-update-icon-cache -q -t -f /usr/share/icons/hicolor || true
fi
EOF
chmod 0755 "${STAGE_DIR}/DEBIAN/postinst"

cat > "${STAGE_DIR}/DEBIAN/postrm" <<'EOF'
#!/usr/bin/env bash
set -e
if command -v update-desktop-database >/dev/null 2>&1; then
    update-desktop-database -q /usr/share/applications || true
fi
if command -v gtk-update-icon-cache >/dev/null 2>&1; then
    gtk-update-icon-cache -q -t -f /usr/share/icons/hicolor || true
fi
EOF
chmod 0755 "${STAGE_DIR}/DEBIAN/postrm"

dpkg-deb --build --root-owner-group "${STAGE_DIR}" "${OUT_DEB}"
echo "==> Package created: ${OUT_DEB}"
ls -lh "${OUT_DEB}"
