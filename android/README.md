# Path of Building for Android

This folder turns Path of Building into an Android app. The Lua code in `src/` runs
unchanged; what is new is a small native host that replaces the Windows-only
SimpleGraphic runtime.

## How it works

- `host/` is a C++ re-implementation of the SimpleGraphic API that PoB's Lua code
  calls (drawing, fonts, images, input, files, background scripts, HTTP). It uses
  SDL2 for the window and input, OpenGL ES 3 for drawing and LuaJIT for the Lua code.
  Drawing, font and layer behaviour follow
  [PathOfBuilding-SimpleGraphic](https://github.com/PathOfBuildingCommunity/PathOfBuilding-SimpleGraphic)
  (MIT, (c) David Gowor).
- `host/lua/lcurl/safe.lua` stands in for Lua-cURL; requests go through Android's
  `HttpURLConnection` (`NativeBridge.java`).
- `app/` is the Android app: `SetupActivity` unpacks the game data on first launch,
  `PoBActivity` (an `SDLActivity`) runs the host.
- `tools/package_data.py` builds the data zip. To keep the APK small, older passive
  tree versions and the timeless jewel tables are left out and downloaded from GitHub
  the first time they are needed (`remote_manifest.txt`, `host/src/fetch.cpp`).

Two small Lua changes support this: `Launch.lua` skips the desktop updater on mobile,
and `Classes/Control.lua` asks for the on-screen keyboard when a text box gets focus.

## Touch controls

| Gesture | Does |
| --- | --- |
| Tap | Left click |
| Double tap | Double click |
| Drag | Click and drag (pan the tree, move sliders, drag items) |
| Long press | Hover only, to read a tooltip without clicking |
| Two-finger drag | Scroll (mouse wheel) |
| Pinch | Zoom the tree (mouse wheel) |

The bar at the bottom adds the keys a phone lacks: on-screen keyboard, sticky
Ctrl/Shift/Alt, right-click mode, Esc, Tab, undo/redo, copy/paste and zoom. "Hide"
folds it away; tap "Tools" in the corner to bring it back. The UI scale can be
changed in PoB's Options (Display scaling).

Builds are saved in `Android/data/org.pathofbuilding.mobile/files/Path of Building/Builds`.

## Building

The APK is built by `.github/workflows/android.yml` on every push to the `android`
branch and published to the `apk` branch. To sign with your own key, add the repository
secrets `POB_KEYSTORE_B64` (base64 of a keystore with alias `pob`) and `POB_KEYSTORE_PASSWORD`.

Desktop test build of the host (Linux):

```sh
git clone https://github.com/LuaJIT/LuaJIT /tmp/luajit && git -C /tmp/luajit checkout 2460b3ff93a1c955de3d62cfc825de7d68dc272e && make -C /tmp/luajit
cmake -S android/host -B /tmp/hostbuild -DLUAJIT_SRC=/tmp/luajit && make -C /tmp/hostbuild
python3 android/tools/package_data.py . /tmp/pob-data.zip && mkdir /tmp/pob && unzip -q /tmp/pob-data.zip -d /tmp/pob
POB_SCRIPT_PATH=/tmp/pob POB_TOUCH=1 /tmp/hostbuild/pob-host
```
