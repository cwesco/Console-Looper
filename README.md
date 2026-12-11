# Console Looper — REAPER extension (macOS)

Port of `Console_Looper_v4_0.lua` to a native extension (`reaper_consolelooper.dylib`).

## Build & install
```
./setup.sh                                   # clones REAPER SDK + WDL/SWELL into vendor/
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build                          # universal arm64+x86_64; copies into UserPlugins
```
Restart REAPER. Actions appear in the Action List under "Console Looper: …".
Run **Console Looper: Show/hide window** (add it to a toolbar / startup action like you did the script).
The engine runs while the window is open (same as the script running).

## Actions
* `Show/hide window` (toggle state follows the window)
* `MIDI/OSC input` – map your controller to this; the *value* selects the learned button, exactly like the
  script's `get_action_context` value. Right-click a control in the window to learn (5 s timeout, Esc cancels).
* One action per control (Buttons 1–12, Launch/Stop cell 1–4, Scroll up/down) for native MIDI/key mapping. *(new)*

## Behaviour kept
Layout, colours, 4-lane view, scrollbar, wheel/arrow keys, drop-file and "+" load, Cmd+drag cell copy,
Grab/Clear/Launch 4, bar-quantised Record and Stop with "Cueing…/Stopping…" states, loop lookahead (10 repeats),
transport stop/start handling, MIDI learn, per-project cell memory (same `ConsoleLooper` ext-state keys, so
existing projects load), floating window position.

## Timing changes (all marked `TIMING:` in `engine.cpp`)
1. **Render-head scheduling.** Launch/record targets are computed from `GetPlayPosition2()` + 50 ms, not the audible
   `GetPlayPosition()`. Presses right before a bar line roll to the next bar instead of starting late/being skipped.
2. **Insert, then play.** When launching from stopped, media is inserted before the transport starts.
3. **Record is grid-aligned.** Recording starts 80 ms *before* the bar line and the take is trimmed to the exact
   bar (start offset) before the glue step; the stop is guarded 30 ms past the end bar. Previously the loop started
   up to one timer tick late, so every recorded loop was shifted off the grid.
4. **Quantised Stop is sample-accurate in audio.** Items are trimmed to the bar line when you press Stop, not when the
   transport finally stops. The Lua version also pushed items/cursor one bar too far after a quantised stop; fixed.
5. **Input is event-driven**: mouse via window messages, MIDI via action hooks (no polling, no dropped repeats of the
   same value — the Lua `val ~= last_val` filter was a polling artefact and is gone).

What is *not* possible: transport commands (`Main_OnCommand`) can only run on the main thread (~30 Hz timer), so the
Stop command itself still lands a few ms after the bar line; (4) makes that inaudible.

## Differences from the Lua script (please read)
* **Lua bug in record completion:** it read the *measure number* returned by `TimeMap2_timeToBeats` as if it were
  beats, so bar count/end time were wrong unless recording from bar 1. The port uses real measures (and multiples
  of the actual bar length, not a fixed 4 beats). If you relied on the old result, say so.
* `EnsureProjectLength` is dropped: `GetSetProjectInfo("PROJECT_LENGTH")` is not a documented key (it was a no-op).
* The gfx-specific *drop guard* (re-asserting the play cursor for 0.5 s after a drop) is dropped; a native window's
  drop doesn't go through REAPER's arrange view. (It could stall playback if left in.)
* The in-window "Dock window in Docker" right-click menu is gone; use REAPER's own docker controls (window is
  registered with the docker as `ConsoleLooperWindow`).
* Window is not auto-reopened at startup (add the toggle action to a startup action list).
* Project tab switches reload that project's cells; `Init_Project` (ensure 4 tracks) runs when the window opens.
* `41385` (the action the script runs when finishing a recording) is called unchanged — I couldn't confirm what it
  is from the SDK; check it's what you intend.

## Verification status
Compiled (syntax + warnings) against the real SDK/SWELL headers on Linux, and `tests/mock_test.cpp` runs the engine
against a mock REAPER (120 BPM) covering launch quantising, queued stop, and both record paths — all pass.
**Not yet run inside REAPER**: I had no macOS/REAPER here. First things to check: window paints and docks,
Cmd+click copy-drag (`VK_CONTROL` = Cmd on SWELL), file drop onto a lane, MIDI-input action receives `val>0`, and
record start/stop behaviour (`1013` toggles). Run the mock test with:
`g++ -std=c++17 -DSWELL_PROVIDED_BY_APP -DSWELL_DLG_WS_DEFAULT_SCALING=128 -I src -I vendor/reaper-sdk/sdk -I vendor/reaper-sdk tests/mock_test.cpp src/engine.cpp -o t && ./t`
