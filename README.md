# Console Looper — REAPER extension (macOS)

Port of **Console Looper v4.5** (`Console_Looper_v4_5.lua`) to a native extension (`reaper_consolelooper.dylib`).

## Build & install
```
./setup.sh                                   # clones REAPER SDK + WDL/SWELL into vendor/
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build                          # universal arm64+x86_64; copies into UserPlugins
```
(or let the GitHub Actions workflow build it). Restart REAPER, then use **Extensions → Console Looper**
or the action *Console Looper: Show/hide window*. The engine runs while the window is open (like the script running).
If a build is blocked by Gatekeeper: `xattr -cr ~/Library/Application\ Support/REAPER/UserPlugins/reaper_consolelooper.dylib`

## Window
Opens **floating** by default (position remembered). Right-click empty space → *Dock window in Docker* to dock it
(your choice is remembered); un-check it to float again. Layout/controls as in v4.5, including the **bar-length slider**
next to *Rec* (1–16 bars, saved per project as `RecordBarLength`).

## Actions
Show/hide window · **MIDI/OSC input** (map a controller to it; the *value* selects the learned button · one action per control (buttons 1–12, launch/stop cell 1–4, scroll up/down) for native MIDI/key mapping.
