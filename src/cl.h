// Console Looper - REAPER extension (macOS)
// Shared declarations. Everything here runs on REAPER's main thread.
#pragma once

#include "reaper_api.h"

#include <map>
#include <optional>
#include <string>
#include <vector>

namespace cl {

// ---------------------------------------------------------------------------
// Behaviour constants (all carried over from Console_Looper_v4_0.lua)
// ---------------------------------------------------------------------------
constexpr int    kViewLimit       = 4;     // VIEW_LIMIT
constexpr double kLoopLookahead   = 2.0;   // LOOP_LOOKAHEAD
constexpr int    kLoopRepeatCount = 10;    // LOOP_REPEAT_COUNT
constexpr double kLearnTimeout    = 5.0;   // LEARN_MODE_TIMEOUT (seconds)
constexpr int    kWindowW         = 350;   // W
constexpr int    kWindowH         = 402;   // H (v5.7)

// ---------------------------------------------------------------------------
// Timing constants (new in the extension - see README "Timing changes")
// ---------------------------------------------------------------------------
// A launch/record target must be at least this far past REAPER's *render* head
// (GetPlayPosition2), otherwise the item lands behind audio that is already
// rendered and starts late or is skipped. Presses closer than this to a bar
// line roll to the next bar.
constexpr double kLaunchMinLead   = 0.050;
// Recording is started this early before the target bar, then the take is
// trimmed to the exact bar line (start offset) before it is glued.
constexpr double kRecordStartLead = 0.100;
// Recording is stopped this long after the end bar line so the media always
// covers the whole last bar; the item is trimmed to the exact bar afterwards.
constexpr double kRecordStopGuard = 0.030;

// ---------------------------------------------------------------------------
// State
// ---------------------------------------------------------------------------
// Follow actions (what a clip does after its follow time) and launch modes - Ableton style.
enum FollowAction { FA_NONE = 0, FA_STOP, FA_AGAIN, FA_PREV, FA_NEXT, FA_FIRST, FA_LAST, FA_ANY, FA_OTHER, FA_COUNT };
enum LaunchMode { LM_TRIGGER = 0, LM_GATE, LM_TOGGLE, LM_REPEAT, LM_COUNT };

// Per-clip settings: saved with the cell in the project and applied whether the window is
// docked or floating (the docked panel is just where they are edited).
struct ClipSettings {
  int mode = LM_TRIGGER;
  bool legato = false;
  int quant = -1;        // -1 = use the global launch/stop quantise
  int warp = 0;          // 0 = global auto-warp setting, 1 = never warp, 2 = always warp
  double gain_db = 0.0;
  int transpose = 0;     // semitones (audio clips)
  int fa_a = FA_NONE;
  int fa_b = FA_NONE;
  int fa_chance = 100;   // % chance of action A (B gets the rest)
  int fa_bars = 0;       // follow time in bars; 0 = follow actions off
  bool oneshot = false;
};

struct Staged {
  std::string path;
  std::string name;
  bool is_looping = true;
  bool stopped = false;
  std::optional<double> item_len;
  std::optional<double> last_end;
  std::optional<double> native_end;
  // Set for recorded loops: the loop is [src_offset, src_offset+loop_len) of `path`, placed as
  // back-to-back items of exactly loop_len (the recorded file has pre-roll/tail around it).
  std::optional<double> src_offset;
  std::optional<double> loop_len;
  std::optional<double> playrate;  // source playrate of a grabbed (already stretched) clip
  // A grabbed in-project MIDI item: its full item state, replayed as back-to-back items. MIDI is
  // never stretched; its length follows the project tempo through its length in quarter notes.
  std::string midi_chunk;
  std::optional<double> midi_len_qn;
  // runtime, set every time the loop is placed (auto-warp may change them)
  double run_len = 0.0;            // timeline length of one repetition (repeat-mode)
  double run_rate = 1.0;           // playrate used for the repetitions
  std::optional<double> warp_rate; // set while auto-warp is stretching this clip (shown in the UI)
  MediaItem* current_item = nullptr;

  ClipSettings cs;
  std::optional<double> anchor_qn;          // where the loop started on the grid (warp re-alignment)
  std::vector<MediaItem*> audition_items;   // removed again in Audition mode
  // follow-action runtime
  bool fa_armed = false;
  double fa_due = 0.0;            // timeline time the action takes effect
  std::string fa_chain_guid;      // cell handed over to, if that hand-over is already scheduled
  double fa_chain_time = 0.0;
};

struct RecordSession {
  MediaTrack* track = nullptr;
  std::string track_guid;
  double start_time = 0.0;
  double end_time = 0.0;
  bool waiting_to_start = true;
  bool manual_stop = false;
};

struct LastRecording {
  std::string guid;
  std::string path;
  double start = 0.0;
  std::optional<Staged> prev;  // what the cell held before this recording
  bool is_midi = false;
};

// Optional REAPER API (6.20+): recent MIDI input events, including the virtual MIDI keyboard.
typedef int (*MidiRecentFn)(int idx, char* buf, int* bufsz, int* ts, int* dev, double* projpos, int* loopcnt);
void Engine_SetMidiRecentApi(MidiRecentFn fn);

struct State {
  bool active = false;  // true while the window is open ("script running")

  std::map<std::string, Staged> staged;  // keyed by track GUID string
  std::map<int, int> midi_map;           // MIDI value -> button id

  double scroll_y = 0.0;
  int prev_play_state = 0;
  std::string last_launched_guid;
  MediaTrack* last_sel_tr = nullptr;
  ReaProject* last_project = nullptr;

  bool learn_mode = false;
  int learn_target = -1;
  double learn_mode_start = 0.0;

  int flash_id = -1;
  double flash_time = 0.0;

  // internal cell-to-cell copy drag (Cmd/Ctrl + drag)
  std::string cell_drag_source_guid;

  // launch/stop feel (saved per project)
  int quant_index = 4;          // see kQuant in engine.cpp (default: 1 bar)
  bool fade_on_launch = true;
  bool fade_on_stop = true;
  bool auto_warp = true;        // stretch loops that don't fit the project tempo onto whole bars
  int fade_in_ms = 0;   // no automatic fades (v5.7)
  int fade_out_ms = 0;
  std::optional<LastRecording> last_recording;

  // direct MIDI input (notes/CCs from any input, virtual keyboard included)
  std::map<int, int> note_map;   // (status&0xF0)<<8 | data1  ->  button id
  bool midi_keys_on = true;      // MIDI keys trigger clips
  unsigned last_midi_seq = 0;
  std::string learn_label;

  int quant_mode = 3;              // bit 1: quantise start, bit 2: quantise stop
  bool audition = false;
  std::string undo_note;
  double retime_at = 0.0;          // pending warp/tempo re-alignment
  double last_bpm = 0.0;
  double delete_armed_at = -10.0;  // first click of the two-click track delete

  // launch modes
  std::string held_guid;     // Gate: cell held down
  std::string repeat_guid;   // Repeat: cell held down
  double repeat_next = 0.0;  // Repeat: next retrigger time

  // recording (v4.5)
  int record_bar_length = 2;  // 1..16, set by the slider next to Rec
  bool is_recording_active = false;
  std::optional<RecordSession> recording_session;
  std::optional<int> saved_repeat_state;
  std::optional<int> saved_auto_punch_state;
  std::optional<double> pending_transport_stop;
  // set when a bar-quantised stop actually fires, so the stop handler uses the
  // intended bar line instead of "the bar after wherever the stop landed"
  std::optional<double> quantized_stop_bar;
};

extern State S;

// ---------------------------------------------------------------------------
// Engine (engine.cpp)
// ---------------------------------------------------------------------------
double Now();
std::string TrackGuid(MediaTrack* tr);
MediaTrack* FindTrackByGuid(const std::string& guid);

void Engine_Open();    // Init_Project + LoadCellMemory + reset runtime state
void Engine_Close();   // clears runtime state
void Engine_Tick();    // everything the Lua Draw_Interface() ran per frame
void Engine_DoAction(int id);              // Do_Action(id)
void Engine_HandleMidiValue(int val);      // the get_action_context "val" path
void Engine_EnterLearn(int target, const char* label);
void Engine_CancelLearn(const char* msg);  // msg may be null

const char* QuantLabel(int index);
int QuantCount();
void SettingsChanged();  // persist launch/stop settings
const char* FollowActionLabel(int index);
const char* LaunchModeLabel(int index);
void Engine_CellPress(MediaTrack* tr, const std::string& guid);   // launch-mode aware press
void Engine_CellRelease(const std::string& guid);                  // Gate/Repeat release
void Engine_DoActionRelease(int id);                               // MIDI note-off for actions 13..16
void Engine_QuickMapKeys();                                        // C D E F launch cells 1-4, G A B C stop them
void Engine_ClearKeyMap();
void Engine_StopAll();                                             // stop every cell, transport keeps rolling
void LaunchClip(MediaTrack* tr, const std::string& guid);
void StopCell(MediaTrack* tr, const std::string& guid);
void LoadClipDialog(const std::string& guid);
void CopyCellTo(const std::string& src_guid, const std::string& dst_guid);
void AssignFileToCell(const std::string& guid, const char* path);
void SaveCellMemory();
double ClampScroll(double v);
bool CellMissing(const Staged& st);
void Engine_ToggleAudition();
void Engine_ClearAll();
void Engine_Undo();
void Engine_RequestRetime();
void Engine_ApplyFades();
void Engine_ApplyClip(const std::string& guid);
void Engine_ForgetBinding();
void Engine_ReleaseHeld();  // the cell's file is no longer on disk

// ---------------------------------------------------------------------------
// Window (ui.cpp)
// ---------------------------------------------------------------------------
bool UI_IsOpen();
void UI_Open();
void UI_Close();
void UI_Toggle();
void UI_Redraw();

// ---------------------------------------------------------------------------
// Toggle command id of "Show/hide window" (main.cpp), for toolbar refresh
// ---------------------------------------------------------------------------
extern int g_cmd_toggle;

}  // namespace cl
