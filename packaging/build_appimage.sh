#!/usr/bin/env bash
set -euo pipefail

# Builds Teknux Penguin and packages it as an x86_64 AppImage for Linux / SteamOS.
BUILD_DIR="${BUILD_DIR:-build-linux}"
APPDIR="${APPDIR:-AppDir}"
export ARCH="${ARCH:-x86_64}"
export APPIMAGE_EXTRACT_AND_RUN="${APPIMAGE_EXTRACT_AND_RUN:-1}"

if [[ "$(uname -s)" != "Linux" ]]; then
    echo "Error: AppImage must be built on Linux x86_64 (or via .github/workflows/build-appimage.yml)."
    exit 1
fi

cmake -S . -B "${BUILD_DIR}" -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/usr
cmake --build "${BUILD_DIR}" -j"$(nproc)"
ctest --test-dir "${BUILD_DIR}" --output-on-failure

rm -rf "${APPDIR}"
DESTDIR="${APPDIR}" cmake --install "${BUILD_DIR}"

if command -v linuxdeploy >/dev/null 2>&1; then
    linuxdeploy --appdir "${APPDIR}" \
        --executable "${APPDIR}/usr/bin/parrotlichii" \
        --desktop-file packaging/parrotlichii.desktop \
        --icon-file assets/icons/teknux_penguin.png \
        --plugin qt \
        --output appimage
else
    echo "Install linuxdeploy + linuxdeploy-plugin-qt to finalize TeknuxPenguin-x86_64.AppImage."
fi
