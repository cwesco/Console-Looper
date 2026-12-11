// Console Looper - performance engine.
// Direct port of the non-GUI half of Console_Looper_v4_0.lua. Where behaviour
// was deliberately changed for timing, the change is marked "TIMING:".
#include "cl.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <set>
#include <vector>

namespace cl {

State S;

double Now() { return time_precise(); }

// ---------------------------------------------------------------------------
// Utilities
// ---------------------------------------------------------------------------
std::string TrackGuid(MediaTrack* tr) {
  if (!tr) return std::string();
  char buf[64] = {0};
  guidToString(GetTrackGUID(tr), buf);
  return buf;
}

MediaTrack* FindTrackByGuid(const std::string& guid) {
  const int n = CountTracks(nullptr);
  for (int i = 0; i < n; ++i) {
    MediaTrack* tr = GetTrack(nullptr, i);
    if (TrackGuid(tr) == guid) return tr;
  }
  return nullptr;
}

static std::vector<MediaTrack*> AllTracks() {
  std::vector<MediaTrack*> v;
  const int n = CountTracks(nullptr);
  v.reserve(n);
  for (int i = 0; i < n; ++i) v.push_back(GetTrack(nullptr, i));
  return v;
}

static bool IsPlaying() { return (GetPlayState() & 1) != 0; }
static bool IsRecordingState() { return (GetPlayState() & 4) != 0; }

static int MeasureAt(double t) {
  int m = 0;
  TimeMap2_timeToBeats(nullptr, t, &m, nullptr, nullptr, nullptr);
  return m;
}
static double MeasureStart(int m) {
  return TimeMap_GetMeasureInfo(nullptr, m, nullptr, nullptr, nullptr, nullptr, nullptr);
}
// First bar line at or after pos (Lua: "if pos > bar_start + 0.001 then measures+1").
static double NextBarStart(double pos) {
  int m = MeasureAt(pos);
  if (pos > MeasureStart(m) + 0.001) ++m;
  return MeasureStart(m);
}
// End of the bar that contains pos (Lua: TimeMap_GetMeasureInfo(0, measures + 1)).
static double BarEndAfter(double pos) { return MeasureStart(MeasureAt(pos) + 1); }

// Position used for quantising a *new* launch/record.
// Lua used GetPlayPosition() (what you hear). Items must be in place before the
// render head (GetPlayPosition2) reaches them, so while playing we schedule
// relative to the render head plus a small safety lead.
// TIMING: render-head based scheduling.
static double SchedulePos() {
  if (!IsPlaying()) return GetCursorPosition();
  return std::max(GetPlayPosition(), GetPlayPosition2() + kLaunchMinLead);
}

static double GetNextQuantizedTime() { return NextBarStart(SchedulePos()); }

double ClampScroll(double v) {
  const int count = CountTracks(nullptr);
  const double max_scroll = std::max(0, count - kViewLimit);
  return std::max(0.0, std::min(v, max_scroll));
}

// ---------------------------------------------------------------------------
// Project init / auto scroll
// ---------------------------------------------------------------------------
static void Init_Project() {
  const int count = CountTracks(nullptr);
  if (count < 4) {
    for (int i = count + 1; i <= 4; ++i) {
      InsertTrackAtIndex(CountTracks(nullptr), true);
      MediaTrack* tr = GetTrack(nullptr, CountTracks(nullptr) - 1);
      char name[32];
      snprintf(name, sizeof(name), "Track %d", i);
      GetSetMediaTrackInfo_String(tr, "P_NAME", name, true);
    }
  }
  MediaTrack* first = GetTrack(nullptr, 0);
  if (first) {
    SetOnlyTrackSelected(first);
    S.last_sel_tr = first;
  }
}

static void AutoScroll() {
  MediaTrack* sel = GetSelectedTrack(nullptr, 0);
  if (!sel || sel == S.last_sel_tr) return;
  const auto tracks = AllTracks();
  int sel_idx = -1;
  for (size_t i = 0; i < tracks.size(); ++i)
    if (tracks[i] == sel) { sel_idx = (int)i + 1; break; }
  if (sel_idx != -1) {
    if (sel_idx <= S.scroll_y) S.scroll_y = sel_idx - 1;
    else if (sel_idx > S.scroll_y + kViewLimit) S.scroll_y = sel_idx - kViewLimit;
  }
  S.scroll_y = ClampScroll(S.scroll_y);
  S.last_sel_tr = sel;
}

// ---------------------------------------------------------------------------
// Cell memory (same project ext-state keys as the Lua script, so existing
// projects load unchanged)
// ---------------------------------------------------------------------------
static const char* kExt = "ConsoleLooper";

void SaveCellMemory() {
  SetProjExtState(nullptr, kExt, "CellCount", "0");
  int count = 0;
  for (auto& kv : S.staged) {
    const Staged& st = kv.second;
    if (st.path.empty()) continue;
    ++count;
    char key[64];
    snprintf(key, sizeof(key), "Cell_%d_guid", count);
    SetProjExtState(nullptr, kExt, key, kv.first.c_str());
    snprintf(key, sizeof(key), "Cell_%d_path", count);
    SetProjExtState(nullptr, kExt, key, st.path.c_str());
    snprintf(key, sizeof(key), "Cell_%d_name", count);
    SetProjExtState(nullptr, kExt, key, st.name.c_str());
    snprintf(key, sizeof(key), "Cell_%d_loop", count);
    SetProjExtState(nullptr, kExt, key, st.is_looping ? "1" : "0");
  }
  char cnt[32];
  snprintf(cnt, sizeof(cnt), "%d", count);
  SetProjExtState(nullptr, kExt, "CellCount", cnt);

  for (auto& kv : S.midi_map) {
    char key[64], val[32];
    snprintf(key, sizeof(key), "MIDI_%d", kv.first);
    snprintf(val, sizeof(val), "%d", kv.second);
    SetProjExtState(nullptr, kExt, key, val);
  }
}

static void LoadCellMemory() {
  char buf[4096];
  buf[0] = 0;
  GetProjExtState(nullptr, kExt, "CellCount", buf, sizeof(buf));
  const int count = atoi(buf);
  if (count > 0) {
    S.staged.clear();
    for (int i = 1; i <= count; ++i) {
      char key[64];
      char guid[256] = {0}, path[4096] = {0}, name[1024] = {0}, loop[16] = {0};
      snprintf(key, sizeof(key), "Cell_%d_guid", i);
      GetProjExtState(nullptr, kExt, key, guid, sizeof(guid));
      snprintf(key, sizeof(key), "Cell_%d_path", i);
      GetProjExtState(nullptr, kExt, key, path, sizeof(path));
      snprintf(key, sizeof(key), "Cell_%d_name", i);
      GetProjExtState(nullptr, kExt, key, name, sizeof(name));
      snprintf(key, sizeof(key), "Cell_%d_loop", i);
      GetProjExtState(nullptr, kExt, key, loop, sizeof(loop));
      if (guid[0] && path[0]) {
        Staged st;
        st.path = path;
        st.name = name;
        st.is_looping = (strcmp(loop, "1") == 0);
        S.staged[guid] = st;
      }
    }
  }

  for (int i = 0;; ++i) {
    char key[256] = {0}, val[256] = {0};
    if (!EnumProjExtState(nullptr, kExt, i, key, sizeof(key), val, sizeof(val))) break;
    if (strncmp(key, "MIDI_", 5) == 0) {
      const int note = atoi(key + 5);
      if (note > 0) S.midi_map[note] = atoi(val);
    }
  }
}

// ---------------------------------------------------------------------------
// Inserting / arming loop items
// ---------------------------------------------------------------------------
// Inserts the clip on `tr` at `target` and returns the new item. Same selection
// and track-name handling as the Lua script (InsertMedia can rename the track).
static MediaItem* InsertClipAt(MediaTrack* tr, const std::string& path, double target) {
  SetOnlyTrackSelected(tr);
  SetEditCurPos(target, false, false);

  char name[1024] = {0};
  GetTrackName(tr, name, sizeof(name));

  std::set<MediaItem*> before;
  for (int i = 0; i < CountTrackMediaItems(tr); ++i) before.insert(GetTrackMediaItem(tr, i));

  if (!InsertMedia(path.c_str(), 0)) return nullptr;
  GetSetMediaTrackInfo_String(tr, "P_NAME", name, true);

  MediaItem* item = nullptr;
  const int n = CountTrackMediaItems(tr);
  for (int i = 0; i < n; ++i) {
    MediaItem* c = GetTrackMediaItem(tr, i);
    if (!before.count(c)) { item = c; break; }
  }
  if (!item) {
    double best = 1e300;
    for (int i = 0; i < n; ++i) {
      MediaItem* c = GetTrackMediaItem(tr, i);
      const double d = std::fabs(GetMediaItemInfo_Value(c, "D_POSITION") - target);
      if (d < best) { best = d; item = c; }
    }
  }
  return item;
}

static void ArmLoopItem(Staged& st, const std::string& guid, MediaItem* item, double target) {
  st.item_len = GetMediaItemInfo_Value(item, "D_LENGTH");
  st.last_end = target + *st.item_len;
  st.stopped = false;
  S.last_launched_guid = guid;

  const double span = *st.item_len * kLoopRepeatCount;
  SetMediaItemInfo_Value(item, "B_LOOPSRC", 1);
  SetMediaItemInfo_Value(item, "D_LENGTH", span);
  st.native_end = target + span;
  st.current_item = item;
}

// ---------------------------------------------------------------------------
// Loop engine / validation
// ---------------------------------------------------------------------------
static void RunLoopEngine() {
  if (!IsPlaying()) return;
  const double play_pos = GetPlayPosition();

  for (auto& kv : S.staged) {
    Staged& st = kv.second;
    if (st.is_looping && st.last_end && st.item_len && *st.item_len > 0 && !st.stopped) {
      while (play_pos > *st.last_end) *st.last_end += *st.item_len;
    }

    if (st.is_looping && st.native_end && !st.stopped && st.current_item && st.item_len &&
        *st.item_len > 0) {
      if (play_pos > (*st.native_end - kLoopLookahead)) {
        MediaTrack* tr = FindTrackByGuid(kv.first);
        const bool muted = tr && GetMediaTrackInfo_Value(tr, "B_MUTE") == 1;
        if (tr && !muted) {
          if (ValidatePtr2(nullptr, st.current_item, "MediaItem*")) {
            const double i_start = GetMediaItemInfo_Value(st.current_item, "D_POSITION");
            const double i_len = GetMediaItemInfo_Value(st.current_item, "D_LENGTH");
            const double new_len = i_len + (*st.item_len * kLoopRepeatCount);
            SetMediaItemInfo_Value(st.current_item, "D_LENGTH", new_len);
            st.native_end = i_start + new_len;
          } else {
            st.native_end.reset();
            st.current_item = nullptr;
          }
        }
      }
    }
  }
}

static void ValidateStagedItems() {
  for (auto& kv : S.staged) {
    Staged& st = kv.second;
    if (!st.last_end) continue;
    MediaTrack* tr = FindTrackByGuid(kv.first);
    if (tr && CountTrackMediaItems(tr) == 0) {
      st.last_end.reset();
      st.item_len.reset();
    }
  }
}

static void SyncStagedToTimeline(MediaTrack* tr, Staged& st) {
  if (st.item_len || st.stopped) return;
  const double play_pos = GetPlayPosition();
  const int n = CountTrackMediaItems(tr);
  for (int i = 0; i < n; ++i) {
    MediaItem* item = GetTrackMediaItem(tr, i);
    const double i_start = GetMediaItemInfo_Value(item, "D_POSITION");
    const double i_len = GetMediaItemInfo_Value(item, "D_LENGTH");
    const double i_end = i_start + i_len;
    if (play_pos >= i_start && play_pos <= i_end) {
      st.item_len = i_len;
      st.last_end = i_end;
      break;
    }
  }
}

// ---------------------------------------------------------------------------
// Launch / stop / grab / load
// ---------------------------------------------------------------------------
void LaunchClip(MediaTrack* tr, const std::string& guid) {
  auto it = S.staged.find(guid);
  if (it == S.staged.end() || it->second.path.empty()) return;
  Staged& st = it->second;

  if (st.last_end && st.is_looping && !st.stopped) return;

  const bool was_playing = IsPlaying();
  const double current_pos = SchedulePos();

  double target_time = 0.0;
  bool queued_after_items = false;
  const int item_count = CountTrackMediaItems(tr);
  if (item_count > 0) {
    double last_end = 0;
    for (int i = 0; i < item_count; ++i) {
      MediaItem* item = GetTrackMediaItem(tr, i);
      const double e = GetMediaItemInfo_Value(item, "D_POSITION") + GetMediaItemInfo_Value(item, "D_LENGTH");
      if (e > last_end) last_end = e;
    }
    if (last_end > current_pos) {
      target_time = last_end;
      queued_after_items = true;
    }
  }
  if (!queued_after_items) target_time = NextBarStart(current_pos);

  if (st.last_end) {
    const double scheduled_start = *st.last_end - st.item_len.value_or(0.0);
    if (std::fabs(target_time - scheduled_start) < 0.001) return;
  }

  Undo_BeginBlock();

  // TIMING: insert first, start the transport afterwards. The Lua script
  // started playback and then inserted, which races the play head.
  MediaItem* item = InsertClipAt(tr, st.path, target_time);
  if (item) ArmLoopItem(st, guid, item, target_time);

  if (!was_playing) {
    SetEditCurPos(target_time, false, false);
    Main_OnCommand(1007, 0);  // Transport: Play
    S.prev_play_state = 1;
  }

  UpdateArrange();
  Undo_EndBlock("Console Launch", -1);
}

static void Launch4Visible() {
  const auto tracks = AllTracks();
  const bool was_playing = IsPlaying();
  const double orig_cursor = GetCursorPosition();

  Undo_BeginBlock();

  const double current_pos = SchedulePos();
  int measures = MeasureAt(current_pos);
  if (current_pos > MeasureStart(measures) + 0.001) ++measures;
  const double next_bar_start = MeasureStart(measures);

  const int base = (int)std::floor(S.scroll_y);
  double sync_position = next_bar_start;
  for (int i = 1; i <= kViewLimit; ++i) {
    const int idx = base + i;
    if (idx < 1 || idx > (int)tracks.size()) continue;
    auto it = S.staged.find(TrackGuid(tracks[idx - 1]));
    if (it == S.staged.end()) continue;
    const Staged& st = it->second;
    if (st.last_end && !st.stopped && *st.last_end > current_pos && *st.last_end > sync_position)
      sync_position = *st.last_end;
  }

  for (int i = 1; i <= kViewLimit; ++i) {
    const int idx = base + i;
    if (idx < 1 || idx > (int)tracks.size()) continue;
    MediaTrack* tr = tracks[idx - 1];
    const std::string guid = TrackGuid(tr);
    auto it = S.staged.find(guid);
    if (it == S.staged.end()) continue;
    Staged& st = it->second;
    const bool already_playing = st.last_end && st.is_looping && !st.stopped;
    if (st.path.empty() || already_playing) continue;

    MediaItem* item = InsertClipAt(tr, st.path, sync_position);
    if (item) ArmLoopItem(st, guid, item, sync_position);
  }

  if (!was_playing) {
    SetEditCurPos(orig_cursor, false, false);
    Main_OnCommand(1007, 0);
    S.prev_play_state = 1;
  }

  UpdateArrange();
  Undo_EndBlock("Console Launch 4", -1);
}

// Extends/truncates the item(s) on `tr` that cover play_pos so they end on bar_end.
static void SetItemsEndAtBar(MediaTrack* tr, double play_pos, double bar_end, bool first_only) {
  const int n = CountTrackMediaItems(tr);
  for (int i = 0; i < n; ++i) {
    MediaItem* item = GetTrackMediaItem(tr, i);
    const double i_start = GetMediaItemInfo_Value(item, "D_POSITION");
    const double i_end = i_start + GetMediaItemInfo_Value(item, "D_LENGTH");
    if (play_pos >= i_start && (first_only ? play_pos <= i_end : play_pos < i_end)) {
      const double new_len = std::max(bar_end - i_start, play_pos - i_start);
      SetMediaItemInfo_Value(item, "D_LENGTH", new_len);
      if (first_only) break;
    }
  }
}

void StopCell(MediaTrack* tr, const std::string& guid) {
  auto it = S.staged.find(guid);
  if (it == S.staged.end()) return;
  Staged& st = it->second;

  if (st.item_len && *st.item_len > 0) {
    const double play_pos = GetPlayPosition();
    SetItemsEndAtBar(tr, play_pos, BarEndAfter(play_pos), true);
  }
  st.last_end.reset();
  st.item_len.reset();
  st.stopped = true;
}

static void GrabClip(MediaTrack* tr, const std::string& guid) {
  if (CountTrackMediaItems(tr) == 0) return;
  MediaItem* item = GetTrackMediaItem(tr, 0);
  MediaItem_Take* take = GetActiveTake(item);
  if (!take) return;

  char path[4096] = {0};
  GetMediaSourceFileName(GetMediaItemTake_Source(take), path, sizeof(path));
  if (!path[0]) {
    ShowConsoleMsg(
        "Console Looper: can't grab this MIDI item - it isn't backed by a file on disk "
        "(imported .mid files and audio work; in-project MIDI recordings don't).\n");
    return;
  }
  std::string name = GetTakeName(take) ? GetTakeName(take) : "";
  if (name.empty()) {
    const char* slash = strrchr(path, '/');
    name = slash ? slash + 1 : path;
  }
  Staged st;
  st.path = path;
  st.name = name;
  st.is_looping = true;
  S.staged[guid] = st;
  SaveCellMemory();
}

void AssignFileToCell(const std::string& guid, const char* path) {
  const char* slash = strrchr(path, '/');
  const char* bslash = strrchr(path, '\\');
  const char* base = slash ? slash + 1 : (bslash ? bslash + 1 : path);
  Staged st;
  st.path = path;
  st.name = base;
  st.is_looping = true;
  S.staged[guid] = st;
}

void LoadClipDialog(const std::string& guid) {
  char path[4096] = {0};
  if (GetUserFileNameForRead(path, "Load audio into cell", "") && path[0]) {
    AssignFileToCell(guid, path);
    SaveCellMemory();
  }
}

void CopyCellTo(const std::string& src_guid, const std::string& dst_guid) {
  auto it = S.staged.find(src_guid);
  if (it == S.staged.end()) return;
  Staged st;
  st.path = it->second.path;
  st.name = it->second.name;
  st.is_looping = it->second.is_looping;
  S.staged[dst_guid] = st;
  SaveCellMemory();
}

// ---------------------------------------------------------------------------
// Transport: bar-quantised stop, stop/start handling
// ---------------------------------------------------------------------------
static void CheckPendingTransportStop() {
  if (!S.pending_transport_stop) return;
  if (!IsPlaying()) {
    S.pending_transport_stop.reset();
    return;
  }
  if (GetPlayPosition() >= *S.pending_transport_stop) {
    S.quantized_stop_bar = *S.pending_transport_stop;
    Main_OnCommand(1016, 0);  // Transport: Stop
    S.pending_transport_stop.reset();
  }
}

static void HandleTransportStop() {
  const int curr = GetPlayState() & 1;

  if (S.prev_play_state == 1 && curr == 0) {
    const double play_pos = GetPlayPosition();
    const int stop_m = MeasureAt(play_pos);
    const double stop_bar_start = MeasureStart(stop_m);

    // TIMING: a bar-quantised stop fires a few ms *after* the bar line. The Lua
    // script then saw "play_pos > bar_start + 0.001" and pushed everything one
    // bar further. When the stop was quantised we know the intended bar line.
    const bool quantized = S.quantized_stop_bar.has_value();
    double bar_end_time;
    if (quantized) bar_end_time = *S.quantized_stop_bar;
    else if (play_pos > stop_bar_start + 0.001) bar_end_time = MeasureStart(stop_m + 1);
    else bar_end_time = play_pos;
    S.quantized_stop_bar.reset();

    for (auto& kv : S.staged) {
      Staged& st = kv.second;
      if (st.is_looping && !st.stopped) {
        // (items were already trimmed to the bar line when the stop was queued)
        if (!quantized) {
          MediaTrack* tr = FindTrackByGuid(kv.first);
          if (tr) SetItemsEndAtBar(tr, play_pos, bar_end_time, false);
        }
        st.last_end.reset();
        st.item_len.reset();
        st.native_end.reset();
        st.stopped = true;
      }
    }

    SetEditCurPos(bar_end_time, true, false);

    if (S.pending_record_start) {
      SetMediaTrackInfo_Value(S.pending_record_start->track, "I_RECARM", 0);
      S.pending_record_start.reset();
    }
    S.pending_record_stop.reset();
  } else if (S.prev_play_state == 0 && curr == 1) {
    for (auto& kv : S.staged) {
      Staged& st = kv.second;
      if (st.is_looping && !st.stopped && st.item_len && *st.item_len > 0) {
        MediaTrack* tr = FindTrackByGuid(kv.first);
        if (tr) {
          for (int i = CountTrackMediaItems(tr) - 1; i >= 0; --i)
            DeleteTrackMediaItem(tr, GetTrackMediaItem(tr, i));
          st.last_end.reset();
          st.item_len.reset();
          st.native_end.reset();
          LaunchClip(tr, kv.first);
        }
      }
    }
  } else if (curr == 0) {
    S.quantized_stop_bar.reset();
  }
  S.prev_play_state = curr;
}

// Queue a transport stop on the next bar line.
// TIMING: items are trimmed to that bar line *now* (sample accurate) instead of
// when the transport finally stops, so audio ends on the bar even though the
// Stop command itself can only be issued on the main thread.
static void QueueTransportStop() {
  const double play_pos = GetPlayPosition();
  const double bar_end = BarEndAfter(play_pos);
  S.pending_transport_stop = bar_end;
  for (auto& kv : S.staged) {
    Staged& st = kv.second;
    if (!st.is_looping || st.stopped) continue;
    MediaTrack* tr = FindTrackByGuid(kv.first);
    if (tr) SetItemsEndAtBar(tr, play_pos, bar_end, false);
    st.native_end.reset();  // stop the loop engine from re-extending the item
  }
  UpdateArrange();
}

// ---------------------------------------------------------------------------
// Recording
// ---------------------------------------------------------------------------
static void RecordAutoPunch() {
  MediaTrack* sel = GetSelectedTrack(nullptr, 0);
  if (!sel) return;

  if (!S.is_recording_active && !S.pending_record_start) {
    Undo_BeginBlock();
    SetMediaTrackInfo_Value(sel, "I_RECARM", 1);
    Main_OnCommand(40252, 0);  // Record: set record mode to normal

    const bool playing = IsPlaying();
    const double start_time = GetNextQuantizedTime();

    if (!playing) {
      SetEditCurPos(start_time, false, false);
      Main_OnCommand(1013, 0);  // Transport: Record
      S.prev_play_state = 1;
      S.is_recording_active = true;
      RecordSession rs;
      rs.track = sel;
      rs.track_guid = TrackGuid(sel);
      rs.start_time = start_time;
      S.recording_session = rs;
    } else {
      PendingRecordStart p;
      p.track = sel;
      p.track_guid = TrackGuid(sel);
      p.start_time = start_time;
      S.pending_record_start = p;
    }
    Undo_EndBlock("Console Record Start", -1);
  } else {
    if (S.pending_record_start) {
      SetMediaTrackInfo_Value(S.pending_record_start->track, "I_RECARM", 0);
      S.pending_record_start.reset();
    } else if (S.recording_session) {
      if (S.pending_record_stop) {
        // second press while waiting on a bar line means "now, not later"
        if (IsRecordingState()) Main_OnCommand(1013, 0);
        S.recording_session->manual_stop = true;
        S.recording_session->completion_time = Now();
        S.recording_session->planned_stop.reset();
        S.pending_record_stop.reset();
      } else {
        const double ref = std::max(GetPlayPosition(), S.recording_session->start_time);
        S.pending_record_stop = MeasureStart(MeasureAt(ref + 0.0005) + 1);
      }
    }
  }
}

static void CheckPendingRecordStart() {
  if (!S.pending_record_start) return;
  if (!IsPlaying()) return;
  // TIMING: start slightly *before* the bar line; the take is trimmed to the
  // exact bar line on completion, so the loop is aligned to the grid instead of
  // starting up to one timer tick late.
  if (GetPlayPosition() >= S.pending_record_start->start_time - kRecordStartLead) {
    Main_OnCommand(1013, 0);
    S.is_recording_active = true;
    RecordSession rs;
    rs.track = S.pending_record_start->track;
    rs.track_guid = S.pending_record_start->track_guid;
    rs.start_time = S.pending_record_start->start_time;
    S.recording_session = rs;
    S.pending_record_start.reset();
  }
}

static void CheckPendingRecordStop() {
  if (!S.pending_record_stop) return;
  if (!IsRecordingState() || !S.recording_session) {
    S.pending_record_stop.reset();
    return;
  }
  if (GetPlayPosition() >= *S.pending_record_stop + kRecordStopGuard) {
    Main_OnCommand(1013, 0);
    S.recording_session->manual_stop = true;
    S.recording_session->completion_time = Now();
    S.recording_session->planned_stop = *S.pending_record_stop;
    S.pending_record_stop.reset();
  }
}

static void CheckRecordingComplete() {
  if (!S.is_recording_active || !S.recording_session) return;
  if (!S.recording_session->manual_stop) return;

  if (!S.recording_session->completion_time) {
    S.recording_session->completion_time = Now();
    return;
  }
  if (Now() - *S.recording_session->completion_time < kRecordSettle) return;

  Undo_BeginBlock();

  const RecordSession rs = *S.recording_session;
  if (IsRecordingState()) Main_OnCommand(1013, 0);

  if (rs.track && ValidatePtr(rs.track, "MediaTrack*")) {
    SetOnlyTrackSelected(rs.track);

    MediaItem* item = GetSelectedMediaItem(nullptr, 0);
    if (item) {
      MediaItem_Take* take0 = GetActiveTake(item);
      const double pos = GetMediaItemInfo_Value(item, "D_POSITION");
      const double len = GetMediaItemInfo_Value(item, "D_LENGTH");
      const double item_end = pos + len;

      // Whole number of bars, measured on the bar grid.
      // (Lua read TimeMap2_timeToBeats' *second* return - the measure number -
      //  as if it were beats, so the bar count and end time were wrong for
      //  anything not starting at bar 1; this uses real measures.)
      const double grid_start = rs.start_time;
      const int m0 = MeasureAt(grid_start + 0.0005);
      int bars;
      if (rs.planned_stop) {
        bars = std::max(1, MeasureAt(*rs.planned_stop + 0.0005) - m0);
      } else {
        const int me = MeasureAt(std::max(item_end, grid_start) - 0.001);
        bars = std::max(1, me - m0 + 1);
      }
      const double new_end_time = MeasureStart(m0 + bars);

      // TIMING: recording began slightly before the bar line - trim the take
      // start onto the exact bar line (non-destructive), so the glued loop file
      // starts exactly on the grid.
      double new_pos = pos;
      if (take0 && pos < grid_start - 1e-6) {
        const double shift = grid_start - pos;
        double rate = GetMediaItemTakeInfo_Value(take0, "D_PLAYRATE");
        if (rate <= 0) rate = 1.0;
        SetMediaItemTakeInfo_Value(take0, "D_STARTOFFS",
                                   GetMediaItemTakeInfo_Value(take0, "D_STARTOFFS") + shift * rate);
        SetMediaItemInfo_Value(item, "D_POSITION", grid_start);
        new_pos = grid_start;
      }
      SetMediaItemInfo_Value(item, "D_LENGTH", new_end_time - new_pos);
      Main_OnCommand(41385, 0);  // same action the Lua script runs here

      if (!ValidatePtr2(nullptr, item, "MediaItem*")) item = GetSelectedMediaItem(nullptr, 0);
      MediaItem_Take* take = item ? GetActiveTake(item) : nullptr;
      if (take) {
        char path[4096] = {0};
        GetMediaSourceFileName(GetMediaItemTake_Source(take), path, sizeof(path));
        const char* tn = GetTakeName(take);
        const double actual_len = GetMediaItemInfo_Value(item, "D_LENGTH");

        Staged st;
        st.path = path;
        st.name = tn ? tn : "";
        st.is_looping = true;
        st.item_len = actual_len;
        st.stopped = true;
        st.current_item = item;
        S.staged[rs.track_guid] = st;
        SaveCellMemory();
        S.flash_id = 2;
        S.flash_time = Now();

        LaunchClip(rs.track, rs.track_guid);
      }
    }
    SetMediaTrackInfo_Value(rs.track, "I_RECARM", 0);
  }

  S.is_recording_active = false;
  S.recording_session.reset();
  UpdateArrange();
  Undo_EndBlock("Console Record Complete", -1);
}

// ---------------------------------------------------------------------------
// MIDI learn / actions
// ---------------------------------------------------------------------------
void Engine_EnterLearn(int target, const char* label) {
  S.learn_mode = true;
  S.learn_target = target;
  S.learn_mode_start = Now();
  std::string msg = std::string("Waiting for MIDI input for ") + label + "...\n";
  ShowConsoleMsg(msg.c_str());
}

void Engine_CancelLearn(const char* msg) {
  S.learn_mode = false;
  S.learn_target = -1;
  if (msg) ShowConsoleMsg(msg);
}

void Engine_HandleMidiValue(int val) {
  if (!S.active || val <= 0) return;
  if (S.learn_mode && S.learn_target > 0) {
    S.midi_map[val] = S.learn_target;
    SaveCellMemory();
    char msg[128];
    snprintf(msg, sizeof(msg), "Mapped MIDI Value %d to Button %d\n", val, S.learn_target);
    ShowConsoleMsg(msg);
    S.learn_mode = false;
    S.learn_target = -1;
  } else {
    auto it = S.midi_map.find(val);
    if (it != S.midi_map.end()) Engine_DoAction(it->second);
  }
}

void Engine_DoAction(int id) {
  if (!S.active) return;
  S.flash_id = id;
  S.flash_time = Now();
  MediaTrack* sel = GetSelectedTrack(nullptr, 0);

  if (id >= 13 && id <= 16) {
    const auto tracks = AllTracks();
    const int idx = (int)std::floor(S.scroll_y) + (id - 12);
    if (idx >= 1 && idx <= (int)tracks.size()) {
      MediaTrack* tr = tracks[idx - 1];
      SetOnlyTrackSelected(tr);
      LaunchClip(tr, TrackGuid(tr));
    }
    return;
  }
  if (id >= 17 && id <= 20) {
    const auto tracks = AllTracks();
    const int idx = (int)std::floor(S.scroll_y) + (id - 16);
    if (idx >= 1 && idx <= (int)tracks.size()) {
      const std::string guid = TrackGuid(tracks[idx - 1]);
      if (S.staged.count(guid)) StopCell(tracks[idx - 1], guid);
    }
    return;
  }
  if (id == 21 || id == 22) {
    S.scroll_y = ClampScroll(S.scroll_y + (id == 21 ? -1 : 1));
    return;
  }

  switch (id) {
    case 1: {
      const int count = CountTracks(nullptr);
      InsertTrackAtIndex(count, true);
      MediaTrack* nt = GetTrack(nullptr, count);
      char name[32];
      snprintf(name, sizeof(name), "Track %d", count + 1);
      GetSetMediaTrackInfo_String(nt, "P_NAME", name, true);
      SetOnlyTrackSelected(nt);
      break;
    }
    case 2: if (sel) GrabClip(sel, TrackGuid(sel)); break;
    case 3: Launch4Visible(); break;
    case 4: Main_OnCommand(40286, 0); break;  // Track: Go to previous track
    case 5: {
      const int count = CountTracks(nullptr);
      if (count > 0) DeleteTrack(GetTrack(nullptr, count - 1));
      break;
    }
    case 6:
      if (sel) {
        S.staged.erase(TrackGuid(sel));
        SaveCellMemory();
      }
      break;
    case 7: RecordAutoPunch(); break;
    case 8: Main_OnCommand(40285, 0); break;  // Track: Go to next track
    case 9: Main_OnCommand(40042, 0); break;  // Go to start of project
    case 10:
      if (IsPlaying()) {
        if (S.pending_transport_stop) {
          Main_OnCommand(1016, 0);
          S.pending_transport_stop.reset();
        } else {
          QueueTransportStop();
        }
      } else {
        Main_OnCommand(1016, 0);
      }
      break;
    case 11: Main_OnCommand(1007, 0); break;  // Play
    case 12: Main_OnCommand(40043, 0); break; // Go to end of project
    default: break;
  }
}

// ---------------------------------------------------------------------------
// Lifecycle / per-tick work
// ---------------------------------------------------------------------------
void Engine_Open() {
  S = State();
  S.active = true;
  Init_Project();
  S.last_project = EnumProjects(-1, nullptr, 0);
  LoadCellMemory();
}

void Engine_Close() { S = State(); }

static void DetectProjectChange() {
  ReaProject* p = EnumProjects(-1, nullptr, 0);
  if (p == S.last_project) return;
  // Project tab switched while open: reload that project's cells/MIDI map.
  S.staged.clear();
  S.midi_map.clear();
  S.pending_record_start.reset();
  S.pending_record_stop.reset();
  S.pending_transport_stop.reset();
  S.quantized_stop_bar.reset();
  S.recording_session.reset();
  S.is_recording_active = false;
  S.last_sel_tr = nullptr;
  S.scroll_y = 0.0;
  S.last_project = p;
  S.prev_play_state = GetPlayState() & 1;
  LoadCellMemory();
}

void Engine_Tick() {
  if (!S.active) return;
  DetectProjectChange();

  if (S.learn_mode && Now() - S.learn_mode_start > kLearnTimeout)
    Engine_CancelLearn("MIDI learn timed out.\n");

  HandleTransportStop();
  ValidateStagedItems();
  RunLoopEngine();
  CheckPendingRecordStart();
  CheckPendingRecordStop();
  CheckRecordingComplete();
  CheckPendingTransportStop();

  AutoScroll();

  // Lua synced staged items to the timeline while drawing each visible lane.
  if (IsPlaying()) {
    const auto tracks = AllTracks();
    const int base = (int)std::floor(S.scroll_y);
    for (int i = 1; i <= kViewLimit; ++i) {
      const int idx = base + i;
      if (idx < 1 || idx > (int)tracks.size()) continue;
      auto it = S.staged.find(TrackGuid(tracks[idx - 1]));
      if (it != S.staged.end() && !it->second.item_len)
        SyncStagedToTimeline(tracks[idx - 1], it->second);
    }
  }
}

}  // namespace cl
