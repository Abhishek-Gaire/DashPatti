#!/usr/bin/env bash
# Build the debug APK and install it on the connected device (#30).
set -euo pipefail
cd "$(dirname "$0")"

./gradlew assembleDebug
adb install -r app/build/outputs/apk/debug/app-debug.apk
