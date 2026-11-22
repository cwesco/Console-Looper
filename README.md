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
Show/hide window · **MIDI/OSC input** (map a controller to it; the *value* selects the learned button, like the
script) · one action per control (buttons 1–12, launch/stop cell 1–4, scroll up/down) for native MIDI/key mapping.

## v4.5 behaviour ported
Fixed-length quantised Rec (length from slider; repeat/auto-punch toggles saved and restored; cancel-on-transport-stop),
Stop cell (deletes queued items the playhead never reached, trims the playing one to the bar end), transport-stop
handling (same delete/trim), Launch/Launch 4, grab/load/drop/Cmd-drag copy, MIDI learn, per-project cell memory
(same `ConsoleLooper` ext-state keys).

## Launch/stop feel, docked controls, Grab
* **Relaunch while playing (Ableton-style):** clicking/triggering a cell that is already playing restarts it from its
  beginning on the next grid point; the old pass is cut exactly there (with a fade-out) and the new one fades in.
  *(Launch 4 still only launches cells that aren't playing.)*
* **Musical quantise** for launch, relaunch, cell stop and the transport Stop: None, 1/8, 1/4, 1/2, 1 Bar (default),
  2 Bars, 4 Bars (cycle with the Q button). Recording keeps its bar grid.
* **Fades:** optional fade-in on launch and fade-out on stop, each with its own length (0–500 ms, default 10 ms, both on).
  Applied as the item's own fade, so it is visible/editable in REAPER. Turning a fade off writes 0 (no fade).
* **Docked layout:** when docked the UI is centred in the docker and an extra panel appears below it:
  *Undo Rec*, *Q: …*, *Fade In: On/Off*, *Fade Out: On/Off* and two fade-length sliders. Right-click any of them to
  MIDI-learn. The same four functions are also actions (Undo last recording, Cycle quantize, Toggle fade-in/fade-out)
  so they work when floating too. Settings are saved per project (`Quantize`, `FadeInMs`, `FadeOutMs`, `FadeOnLaunch`, `FadeOnStop`).
* **Undo Rec** removes the last recorded loop (all its repetitions) and restores whatever the cell held before; pressing
  it during a recording cancels the recording. The audio file stays on disk.
* **Grab** now takes the *selected clip* (item), exactly as it appears — a trimmed clip keeps its offset/length — and puts it
  in that clip's own track cell. Nothing selected = nothing grabbed.

## Fixes for your reported issues
* **Floating by default**, docking optional (see above).
* **Rapid launch/stop**: items queued ahead of the playhead are now deleted by *Stop cell* and on transport stop; the
  bar-quantised *Stop* also removes anything queued at/after the stop bar the moment you press it (no stray blip).

## Timing changes (marked `TIMING:` in `engine.cpp`)
1. Launch/record targets are scheduled from the render head (`GetPlayPosition2`) + 50 ms, not the audible position, so
   presses just before a bar line roll to the next bar instead of starting late or being skipped.
2. When launching from stopped, media is inserted *before* the transport starts.
3. Record starts 100 ms **before** the bar line (transport pre-rolls 100 ms when stopped) and the take's start offset is
   trimmed onto the exact bar — the loop is grid-aligned instead of late by up to one timer tick.
4. Quantised **Stop** is sample-accurate in audio: items are trimmed to the bar at press time; the cursor/items no
   longer land a bar too far after a quantised stop.
5. Input is event-driven (window messages / action hooks), not polled.
Not possible: transport commands run on the main thread (~30 Hz), so the Stop *command* still lands a few ms late;
(4) makes that inaudible.

## Deliberate differences from the Lua
* **Rec stop** (pressing *Stop* while recording) ends on the **next bar line**; v4.5 stopped instantly and then set the
  item to the full slider length although the audio was shorter. Pressing Rec while it is still cueing cancels it.
* **Recorded loops are exact.** The recorded file always runs a little past the end bar (and, with the early start, a little
  before the start bar), and looping that file repeats at the *file* length, so the loop drifted off the grid. Now the recorded
  item is trimmed to exactly the set bar length and the repeats are separate back-to-back items of that exact length
  (same trim), so every repeat starts and ends on the bar line. The loop length/offset are saved per cell
  (`Cell_n_len`, `Cell_n_off`; older projects are unaffected) so relaunching a recorded cell is exact too.
* Recorded loops keep extending like launched loops (in v4.5 they ended after 10 repeats).
* When picking the recorded item, the nearest to the start wins (an older loop covering the region can't be mistaken for it).
* `EnsureProjectLength` dropped (`PROJECT_LENGTH` isn't a documented `GetSetProjectInfo` key — it was a no-op).
* The gfx *drop guard* is dropped (a native window's drops don't touch REAPER's cursor).
* Not auto-reopened at startup (add the toggle action to a startup action list).
* Project tab switch reloads that project's cells; `Init_Project` runs when the window opens.

## Verification status
Compiled against the real SDK/SWELL headers (Linux, syntax + warnings) and `tests/mock_test.cpp` exercises the engine
against a mock REAPER (120 BPM): launch quantising, quantised stop, rapid launch/stop, both record paths, slider length,
cancel — all pass. **Not run inside REAPER yet.** Check first: window paints/floats/docks, Cmd+click copy-drag,
file drop, MIDI-input action value, record start/stop (`1013` toggles), slider drag.
Mock test: `g++ -std=c++17 -DSWELL_PROVIDED_BY_APP -I src -I vendor/reaper-sdk/sdk -I vendor/reaper-sdk tests/mock_test.cpp src/engine.cpp -o t && ./t`
(on Linux add `-DSWELL_DLG_WS_DEFAULT_SCALING=128` for ui.cpp only).
