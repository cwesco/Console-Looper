// Console Looper - REAPER extension (macOS)
// Shared declarations. Everything here runs on REAPER's main thread.
#pragma once

#include "reaper_api.h"

#include <map>
#include <optional>
#include <string>

namespace cl {

// ---------------------------------------------------------------------------
// Behaviour constants (all carried over from Console_Looper_v4_0.lua)
// ---------------------------------------------------------------------------
constexpr int    kViewLimit       = 4;     // VIEW_LIMIT
constexpr double kLoopLookahead   = 2.0;   // LOOP_LOOKAHEAD
constexpr int    kLoopRepeatCount = 10;    // LOOP_REPEAT_COUNT
constexpr double kLearnTimeout    = 5.0;   // LEARN_MODE_TIMEOUT (seconds)
constexpr int    kWindowW         = 350;   // W
constexpr int    kWindowH         = 325;   // H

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
  MediaItem* current_item = nullptr;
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
};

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
  int fade_in_ms = 10;
  int fade_out_ms = 10;
  std::optional<LastRecording> last_recording;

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
void LaunchClip(MediaTrack* tr, const std::string& guid);
void StopCell(MediaTrack* tr, const std::string& guid);
void LoadClipDialog(const std::string& guid);
void CopyCellTo(const std::string& src_guid, const std::string& dst_guid);
void AssignFileToCell(const std::string& guid, const char* path);
void SaveCellMemory();
double ClampScroll(double v);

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
