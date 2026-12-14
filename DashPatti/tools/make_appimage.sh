#!/usr/bin/env bash
# tools/make_appimage.sh — package the raylib client as an AppImage (#48).
#
# Usage: tools/make_appimage.sh [cmake-build-dir] [output.AppImage]
# Needs appimagetool on PATH (or APPIMAGETOOL=/path/to/appimagetool).
# The build dir must contain the raylib client (DASHPATTI_BUILD_RAYLIB=ON).
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
BUILD="${1:-${ROOT}/DashPatti/build-rl}"
OUT="${2:-${ROOT}/dashpatti-x86_64.AppImage}"
TOOL="${APPIMAGETOOL:-appimagetool}"

if [ ! -x "${BUILD}/dashpatti_rl_client" ]; then
    echo "missing ${BUILD}/dashpatti_rl_client (configure with -DDASHPATTI_BUILD_RAYLIB=ON)" >&2
    exit 1
fi
if ! command -v "${TOOL}" >/dev/null 2>&1; then
    echo "appimagetool not found; set APPIMAGETOOL=/path/to/appimagetool" >&2
    exit 1
fi

APPDIR="$(mktemp -d)"
chmod 755 "${APPDIR}"
trap 'rm -rf "${APPDIR}"' EXIT

install -Dm755 "${BUILD}/dashpatti_rl_client" "${APPDIR}/usr/bin/dashpatti_rl_client"
install -d "${APPDIR}/usr/share/dashpatti/client_rl"
cp -a "${ROOT}/DashPatti/client_rl/assets" "${APPDIR}/usr/share/dashpatti/client_rl/"

install -Dm644 "${ROOT}/DashPatti/assets/icons/linux/icons/hicolor/512x512/apps/dashpatti.png" \
    "${APPDIR}/dashpatti.png"
install -Dm644 "${ROOT}/DashPatti/assets/icons/linux/dashpatti.desktop" \
    "${APPDIR}/usr/share/applications/dashpatti.desktop"
sed -i 's/^Exec=.*/Exec=dashpatti_rl_client --local/' "${APPDIR}/usr/share/applications/dashpatti.desktop"
cp "${APPDIR}/usr/share/applications/dashpatti.desktop" "${APPDIR}/dashpatti.desktop"
install -Dm644 "${ROOT}/DashPatti/assets/icons/linux/dashpatti.appdata.xml" \
    "${APPDIR}/usr/share/metainfo/dashpatti.appdata.xml"

cat > "${APPDIR}/AppRun" <<'SH'
#!/bin/sh
HERE="$(dirname "$(readlink -f "$0")")"
if [ "$#" -eq 0 ]; then
    set -- --local
fi
exec "$HERE/usr/bin/dashpatti_rl_client" "$@"
SH
chmod +x "${APPDIR}/AppRun"

ARCH=x86_64 "${TOOL}" "${APPDIR}" "${OUT}"
echo "wrote ${OUT}"
