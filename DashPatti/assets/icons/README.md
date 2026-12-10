# DashPatti icon set (teal card fan, Devanagari १० + Patti)

Android, Windows, Linux, macOS (no iOS).

- Android: copy `android/res/*` into `app/src/main/res/`; manifest uses `@mipmap/ic_launcher` and `@mipmap/ic_launcher_round`. Adaptive + monochrome layers and `play_store_512.png` included.
- Windows: `windows/dashpatti.ico` (16-256 px) + `dashpatti.rc` (add to the exe target in CMake).
- macOS: `macos/dashpatti.icns` into `Contents/Resources/`, Info.plist `CFBundleIconFile` = `dashpatti`.
- Linux: `linux/icons/hicolor/` + `linux/dashpatti.desktop`.
- In-game: `window_icon_256.png` -> raylib `SetWindowIcon`.
- `svg/` has the editable masters.

At 48 px and below the "Patti" word is dropped (and the corner pips at 32 px and below) so the १० stays readable.

## Wired up in this repo

- **In-game** — `client_rl/app.cpp` loads `window_icon_256.png` with
  `SetWindowIcon()` right after `InitWindow()`; a missing file is harmless.
- **Windows** — CMake compiles `windows/dashpatti.rc` (and copies
  `windows/dashpatti.ico` beside it) into the client target on `WIN32`.
  Cross builds without a resource compiler can use `-DDASHPATTI_WINDOWS_ICON=OFF`.
- **Linux** — `cmake --install` installs `linux/icons/hicolor` into `share/icons`
  and `linux/dashpatti.desktop` into `share/applications`.
- **Android** — `android/res/*` is ready to merge into `app/src/main/res`, with
  `android:icon="@mipmap/ic_launcher"` and `android:roundIcon="@mipmap/ic_launcher_round"`.
  There is no Android target in this repo yet.
- **macOS** — `macos/dashpatti.icns` goes into `Contents/Resources/` with
  `CFBundleIconFile=dashpatti`. There is no bundle target in this repo yet.
