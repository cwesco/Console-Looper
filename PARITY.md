# Parity with Console Looper v5.7 (Lua)

## Ported
Menu bar and menu; main, Mixer, Global, Clip and MIDI Learn pages in the script's layout; waveforms, track names,
one-shot / loop marks, MISSING files; draggable and CC-mappable scrollbar; two-click track delete and Clear All Media;
Print / Audition; Undo Last; follow actions; quantise start / stop; half-bar relaunch; Legato join;
Warp re-alignment on toggle and tempo change; themes; auto-crossfade off while open; focus back to REAPER.

## Known differences
- Pitch changes audio clips only (the script also transposes MIDI notes)
- Clip page settings and MIDI mappings saved by the Lua script are not read
- Bar maths for Warp re-alignment assumes 4/4
- Windows and Linux are not built (CMake targets macOS)

## Timing
Still REAPER's main thread. Loop items are written ahead on the timeline, so REAPER's audio engine starts them.
An extra 10 ms window timer runs the engine between REAPER's ~30 Hz timer calls while the window is open.
