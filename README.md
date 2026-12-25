# Console Looper — REAPER extension (macOS)

> **v5.7 port:** the window now follows the Lua script page for page. Where the notes below mention side panels or older behaviour, [PARITY.md](PARITY.md) is current.

Port of **Console Looper** (v4.5 base, moving toward v5.7: see [PARITY.md](PARITY.md)) to a native extension (`reaper_consolelooper.dylib`).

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
* **Grab** takes the *selected clip* (item) exactly as it appears — a trimmed clip keeps its offset/length — and puts it into
  the **selected track's cell** (the red-outlined lane; if no track is selected, the clip's own track). Select the clip in the
  arrangement, move the cell selection with Up/Down (or click an empty cell), press Grab. Nothing selected = nothing grabbed.
* **MIDI items** can be grabbed the same way, including in-project MIDI that has no file: the whole item is stored in the cell
  (saved with the project) and replayed on launch. MIDI follows the project tempo through its length in quarter notes and, like
  audio, is time-stretched (take playrate) onto whole bars by auto-warp when it doesn't fit.
* **Drag and drop:** files dropped from Finder (and from REAPER's Media Explorer, which drags files) onto a lane are supported.
  Dragging an item straight out of the arrangement is not something REAPER passes to extension windows — use Grab.

## Triggering clips from MIDI keys / the virtual MIDI keyboard
Notes and CCs are read straight from REAPER's MIDI input history (needs REAPER 6.20+), so the **Virtual MIDI Keyboard** (View ->
Virtual MIDI Keyboard) and hardware both work - no Action List mapping and no track arming needed. Mapping is by **note number**
(the old "MIDI/OSC input" action could only see velocity, so every key at the same velocity looked identical).
* Right-click empty space in the window -> **Quick-map MIDI keys**: C4 D4 E4 F4 launch cells 1-4, G4 A4 B4 C5 stop cells 1-4,
  D5 = Stop All. (REAPER names note 60 "C4".)
* Or **learn**: right-click any control (cell, Stop, button, scroll bar, docked panel buttons), then play a key. The console shows
  `Mapped MIDI note 60 (C4) to Cell 1 LAUNCH`. Mappings are saved with the project (`NOTE_*`).
* Note-off is seen by Gate / Repeat launch modes. Keys are ignored while recording (so you can play the keyboard to record) and
  can be switched off with *MIDI keys trigger clips* in the same right-click menu.
* If nothing happens: check the console for the learn message; make sure the keyboard window is open and that
  Preferences -> MIDI Devices doesn't have the input disabled.

## Floating by default, Dock / Float button
The window opens **floating** (the old saved "docked" setting from earlier builds is ignored: the new key is `dockmode`). The small
**Dock / Float** button in the top-right corner of the looper (or right-click empty space) switches between a REAPER docker and a
floating window; your choice is remembered. The side panels are shown whenever the window is wide enough (about 1050 layout units
or more) - docked *or* floating - and stack below the main block in a narrow docker. The layout follows the window's real state
(`DockIsChildOfDock`), not just our own flag, so it also works if REAPER docked the window itself.

## Docked layout: two side panels
When docked, the main looper stays centred and two panels fill the free space beside it (if the dock is too narrow they stack below
instead). **Left = GLOBAL**: Undo Rec, Stop All, Warp (auto-warp on/off, with LED), MIDI Keys on/off, Map Keys, Quantize menu with a
grid graphic, Fade In / Fade Out / Rec Length knobs (fade shapes and bar ticks drawn inside the knobs) and Fade In / Fade Out on/off LEDs.
**Right = CLIP** (the selected cell): launch mode pills, Legato LED, Q override, Warp Global/Off/On, follow action A and B menus,
and knobs for Chance A/B, Follow time, Gain and Pitch. Drag a knob up/down to change it, right-click a knob to reset it, right-click
a button to MIDI-learn it. Everything is saved with the project and also applies when the window is floating.

## Clip settings, follow actions, launch modes
The **Clip** panel (right side when docked) edits the *selected cell* (the red-outlined lane). The settings are saved with
the cell in the project (`Cell_n_cs`) and apply whether the window is docked or floating. Replacing a cell's clip (drop, Grab,
Record) keeps the cell's settings; Cmd-drag copy copies them.
* **Follow actions:** after *N bars* (slider, 0 = off) the clip runs action **A** or **B** (chance slider): Stop, Play Again,
  Previous, Next, First, Last, Any, Other. Previous/Next/First/Last/Any/Other pick among the cells that hold a clip, in track order
  (they wrap). The hand-over is placed ahead of time, so the old clip ends exactly where the new one begins; the selection and
  edit cursor are not moved. Stopping the clip before the follow time cancels the scheduled hand-over.
* **Launch modes:** *Trigger* (default), *Toggle* (press again = stop), *Gate* (plays while held; release stops, also before it
  has started), *Repeat* (retriggers on the grid while held; release stops). Mouse press/release is used in the window; for
  mapped MIDI the note-off must reach the action (value 0, second value -1).
* **Legato:** the clip takes over at the phase of the clip that is playing (the one launched last, or the one handing over via a
  follow action) instead of starting from its beginning; launching a clip that is already playing does nothing.
* **Quantise override / Warp (Global, Off, On) / Gain / Transpose** per clip. Changes apply the next time the clip is (re)launched.
  Transpose uses the take pitch, so it affects audio only.
* **Stop All** (docked button + action): stops every cell on its grid with fades; the transport keeps running.
* **Clip progress:** a bar along the bottom of each playing cell (blinking while a launch is queued); small tags show
  launch mode (G/T/R), legato (L) and follow actions (FA).

## MIDI recording (virtual keyboard)
Recording MIDI now follows the same exact-bar scheme as audio: the recorded item is trimmed to the bars with REAPER's own MIDI
extents, the whole item is kept as the cell's content and replayed as back-to-back items (no source looping, so no drift).
To use the virtual keyboard: set the track's input to *MIDI -> Virtual MIDI keyboard* (or All MIDI inputs), open the keyboard
(View -> Virtual MIDI Keyboard), press Rec. Notes played in the 100 ms before the first bar line are not part of the loop.

## Auto-warp
Clips that don't fit the project tempo are time-stretched onto whole bars when they are launched (take playrate,
pitch preserved, project-default stretch algorithm — change it in Project Settings → Media/Stretch).
* Works from the clip's natural length: the bar count that needs the least stretch (1, 2, 3, 4, 6, 8, 12, 16, 24 or 32 bars)
  is chosen, and the loop repeats at exactly that length so it stays on the grid.
* Applies to audio, MIDI (files and grabbed items) and your own recorded loops: a loop recorded at 120 BPM follows if you later change the project to
  100 BPM (it's re-fitted every time it is launched or relaunched).
* Already-matching clips (within 0.1 %) are left untouched; anything that would need more than ~43 % stretch (one-shots,
  non-loops) is left at its natural speed. Cells show `(warp 1.21x)` while a clip is being stretched.
* **Warp: On/Off** button in the docked panel, or the action *Toggle auto-warp to project tempo*. Saved per project (`AutoWarp`).
* Grab now also remembers a clip's own playrate, so a stretched clip keeps its speed.
* Limitation: it uses the clip's length, not transient/tempo analysis; a loop that isn't a whole number of bars at its native
  tempo (e.g. 3.5 bars) will be fitted to the nearest bar count.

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
Layout preview (draws the real UI code through a fake drawing layer): build `tests/render_ui.cpp` with `src/ui.cpp src/engine.cpp`, run `render_ui clip 1365 325 > a.json`, then `python3 tests/render.py a.json a.png`.
Mock test: `g++ -std=c++17 -DSWELL_PROVIDED_BY_APP -I src -I vendor/reaper-sdk/sdk -I vendor/reaper-sdk tests/mock_test.cpp src/engine.cpp -o t && ./t`
(on Linux add `-DSWELL_DLG_WS_DEFAULT_SCALING=128` for ui.cpp only).
