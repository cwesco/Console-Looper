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

static void CancelActiveRecording();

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

// ---- musical grid for launch / stop (record keeps its bar grid) -------------------
struct QuantDef { const char* label; double qn; int bars; };
static const QuantDef kQuant[] = {
    {"None", 0.0, 0}, {"1/8", 0.5, 0}, {"1/4", 1.0, 0}, {"1/2", 2.0, 0},
    {"1 Bar", 0.0, 1}, {"2 Bars", 0.0, 2}, {"4 Bars", 0.0, 4}};
static const int kQuantCount = (int)(sizeof(kQuant) / sizeof(kQuant[0]));

int QuantCount() { return kQuantCount; }
const char* QuantLabel(int i) { return kQuant[std::max(0, std::min(i, kQuantCount - 1))].label; }

// First grid point at or after pos for the selected launch quantisation.
static double NextGridTime(double pos) {
  const QuantDef& q = kQuant[std::max(0, std::min(S.quant_index, kQuantCount - 1))];
  if (q.bars == 0 && q.qn == 0.0) return pos;  // None: as soon as possible
  if (q.bars > 0) {
    int m = MeasureAt(pos);
    if (pos > MeasureStart(m) + 0.001) ++m;
    if (q.bars > 1) {
      const int r = ((m % q.bars) + q.bars) % q.bars;
      if (r) m += q.bars - r;
    }
    return MeasureStart(m);
  }
  const double qn = TimeMap2_timeToQN(nullptr, pos);
  return TimeMap2_QNToTime(nullptr, std::ceil(qn / q.qn - 1e-4) * q.qn);
}

// Fades (seconds); always written explicitly so "off" really means no fade.
static void ApplyFadeIn(MediaItem* item) {
  const double len = GetMediaItemInfo_Value(item, "D_LENGTH");
  const double f = S.fade_on_launch ? std::min(S.fade_in_ms / 1000.0, len) : 0.0;
  SetMediaItemInfo_Value(item, "D_FADEINLEN", f);
}
static void ApplyFadeOut(MediaItem* item, double new_len) {
  const double f = S.fade_on_stop ? std::min(S.fade_out_ms / 1000.0, new_len) : 0.0;
  SetMediaItemInfo_Value(item, "D_FADEOUTLEN", f);
}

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

void SettingsChanged() { SaveCellMemory(); }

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
    if (st.loop_len) {  // recorded loops (new keys; older projects simply don't have them)
      char v[64];
      snprintf(key, sizeof(key), "Cell_%d_len", count);
      snprintf(v, sizeof(v), "%.9f", *st.loop_len);
      SetProjExtState(nullptr, kExt, key, v);
      snprintf(key, sizeof(key), "Cell_%d_off", count);
      snprintf(v, sizeof(v), "%.9f", st.src_offset.value_or(0.0));
      SetProjExtState(nullptr, kExt, key, v);
    }
  }
  char cnt[32];
  snprintf(cnt, sizeof(cnt), "%d", count);
  SetProjExtState(nullptr, kExt, "CellCount", cnt);
  char rbl[16];
  snprintf(rbl, sizeof(rbl), "%d", S.record_bar_length);
  SetProjExtState(nullptr, kExt, "RecordBarLength", rbl);
  {
    char v[16];
    snprintf(v, sizeof(v), "%d", S.quant_index);
    SetProjExtState(nullptr, kExt, "Quantize", v);
    snprintf(v, sizeof(v), "%d", S.fade_in_ms);
    SetProjExtState(nullptr, kExt, "FadeInMs", v);
    snprintf(v, sizeof(v), "%d", S.fade_out_ms);
    SetProjExtState(nullptr, kExt, "FadeOutMs", v);
    SetProjExtState(nullptr, kExt, "FadeOnLaunch", S.fade_on_launch ? "1" : "0");
    SetProjExtState(nullptr, kExt, "FadeOnStop", S.fade_on_stop ? "1" : "0");
  }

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

  char rbl[32] = {0};
  GetProjExtState(nullptr, kExt, "RecordBarLength", rbl, sizeof(rbl));
  S.record_bar_length = rbl[0] ? std::max(1, std::min(16, atoi(rbl))) : 2;
  if (rbl[0] && atoi(rbl) == 0) S.record_bar_length = 2;

  {
    char v[16];
    v[0] = 0;
    GetProjExtState(nullptr, kExt, "Quantize", v, sizeof(v));
    S.quant_index = v[0] ? std::max(0, std::min(atoi(v), QuantCount() - 1)) : 4;
    v[0] = 0;
    GetProjExtState(nullptr, kExt, "FadeInMs", v, sizeof(v));
    S.fade_in_ms = v[0] ? std::max(0, std::min(atoi(v), 500)) : 10;
    v[0] = 0;
    GetProjExtState(nullptr, kExt, "FadeOutMs", v, sizeof(v));
    S.fade_out_ms = v[0] ? std::max(0, std::min(atoi(v), 500)) : 10;
    v[0] = 0;
    GetProjExtState(nullptr, kExt, "FadeOnLaunch", v, sizeof(v));
    S.fade_on_launch = v[0] ? (v[0] == '1') : true;
    v[0] = 0;
    GetProjExtState(nullptr, kExt, "FadeOnStop", v, sizeof(v));
    S.fade_on_stop = v[0] ? (v[0] == '1') : true;
  }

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
        char lenv[64] = {0}, offv[64] = {0};
        snprintf(key, sizeof(key), "Cell_%d_len", i);
        GetProjExtState(nullptr, kExt, key, lenv, sizeof(lenv));
        snprintf(key, sizeof(key), "Cell_%d_off", i);
        GetProjExtState(nullptr, kExt, key, offv, sizeof(offv));
        if (lenv[0] && atof(lenv) > 0) {
          st.loop_len = atof(lenv);
          st.src_offset = atof(offv);
        }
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

static bool IsRepeatMode(const Staged& st) {
  return st.is_looping && st.loop_len && *st.loop_len > 0 && !st.path.empty();
}

// One loop repetition as its own item of exactly loop_len (so the audio ends on the bar
// no matter how much extra audio the recorded file holds before/after the loop).
static MediaItem* AddLoopItem(MediaTrack* tr, const Staged& st, double pos) {
  MediaItem* item = AddMediaItemToTrack(tr);
  if (!item) return nullptr;
  MediaItem_Take* take = AddTakeToMediaItem(item);
  PCM_source* src = take ? PCM_Source_CreateFromFile(st.path.c_str()) : nullptr;
  if (!take || !src) {
    DeleteTrackMediaItem(tr, item);
    return nullptr;
  }
  GetSetMediaItemTakeInfo(take, "P_SOURCE", src);  // item takes ownership
  SetMediaItemInfo_Value(item, "D_POSITION", pos);
  SetMediaItemInfo_Value(item, "D_LENGTH", *st.loop_len);
  SetMediaItemInfo_Value(item, "B_LOOPSRC", 0);
  SetMediaItemInfo_Value(item, "D_FADEINLEN", 0.0);   // fades only where we ask for them
  SetMediaItemInfo_Value(item, "D_FADEOUTLEN", 0.0);
  SetMediaItemTakeInfo_Value(take, "D_STARTOFFS", st.src_offset.value_or(0.0));
  char nm[1024];
  snprintf(nm, sizeof(nm), "%s", st.name.c_str());
  GetSetMediaItemTakeInfo_String(take, "P_NAME", nm, true);
  UpdateItemInProject(item);
  return item;
}

// Adds `count` consecutive repetitions starting at `from`; returns how many were created.
static int AppendRepeats(MediaTrack* tr, const Staged& st, double from, int count, MediaItem** last) {
  int made = 0;
  for (int i = 0; i < count; ++i) {
    MediaItem* it = AddLoopItem(tr, st, from + i * *st.loop_len);
    if (!it) break;
    if (last) *last = it;
    ++made;
  }
  return made;
}

// Places a loop on `tr` at `target` and arms the cell state (plain file or repeat-mode).
static bool PlaceLoop(MediaTrack* tr, const std::string& guid, Staged& st, double target) {
  if (IsRepeatMode(st)) {
    SetOnlyTrackSelected(tr);
    SetEditCurPos(target, false, false);
    MediaItem* last = nullptr;
    const int made = AppendRepeats(tr, st, target, kLoopRepeatCount, &last);
    if (made == 0) return false;
    // fade-in on the first repetition only
    for (int i = CountTrackMediaItems(tr) - 1; i >= 0; --i) {
      MediaItem* it = GetTrackMediaItem(tr, i);
      if (std::fabs(GetMediaItemInfo_Value(it, "D_POSITION") - target) < 1e-6) {
        ApplyFadeIn(it);
        break;
      }
    }
    st.item_len = *st.loop_len;
    st.last_end = target + *st.loop_len;
    st.stopped = false;
    S.last_launched_guid = guid;
    st.native_end = target + *st.loop_len * made;
    st.current_item = last;
    return true;
  }
  MediaItem* item = InsertClipAt(tr, st.path, target);
  if (!item) return false;
  ArmLoopItem(st, guid, item, target);
  SetMediaItemInfo_Value(item, "D_FADEOUTLEN", 0.0);
  ApplyFadeIn(item);
  return true;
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

    if (!(st.is_looping && st.native_end && !st.stopped && st.item_len && *st.item_len > 0)) continue;
    if (play_pos <= (*st.native_end - kLoopLookahead)) continue;

    MediaTrack* tr = FindTrackByGuid(kv.first);
    const bool muted = tr && GetMediaTrackInfo_Value(tr, "B_MUTE") == 1;
    if (!tr || muted) continue;

    if (IsRepeatMode(st)) {
      MediaItem* last = nullptr;
      const int made = AppendRepeats(tr, st, *st.native_end, kLoopRepeatCount, &last);
      if (made > 0) {
        *st.native_end += *st.loop_len * made;
        st.current_item = last;
      } else {
        st.native_end.reset();
      }
    } else if (st.current_item) {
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
// Ableton-style relaunch: a clip that is already playing restarts from its beginning on the
// next grid point. The old pass is cut (with a fade-out) exactly where the new one starts.
static void RelaunchPlaying(MediaTrack* tr, const std::string& guid, Staged& st) {
  Undo_BeginBlock();
  const double target = NextGridTime(SchedulePos());
  for (int i = CountTrackMediaItems(tr) - 1; i >= 0; --i) {
    MediaItem* item = GetTrackMediaItem(tr, i);
    const double i_start = GetMediaItemInfo_Value(item, "D_POSITION");
    const double i_end = i_start + GetMediaItemInfo_Value(item, "D_LENGTH");
    if (i_start >= target - 0.001) {
      DeleteTrackMediaItem(tr, item);  // anything already queued from this point on
    } else if (i_end > target) {
      const double new_len = target - i_start;
      SetMediaItemInfo_Value(item, "D_LENGTH", new_len);
      ApplyFadeOut(item, new_len);
    }
  }
  st.last_end.reset();
  st.item_len.reset();
  st.native_end.reset();
  st.stopped = true;
  PlaceLoop(tr, guid, st, target);
  UpdateArrange();
  Undo_EndBlock("Console Relaunch", -1);
}

void LaunchClip(MediaTrack* tr, const std::string& guid) {
  auto it = S.staged.find(guid);
  if (it == S.staged.end() || it->second.path.empty()) return;
  Staged& st = it->second;

  if (st.last_end && st.is_looping && !st.stopped) {
    if (IsPlaying()) RelaunchPlaying(tr, guid, st);
    return;
  }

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
  if (!queued_after_items) target_time = NextGridTime(current_pos);

  if (st.last_end) {
    const double scheduled_start = *st.last_end - st.item_len.value_or(0.0);
    if (std::fabs(target_time - scheduled_start) < 0.001) return;
  }

  Undo_BeginBlock();

  // TIMING: insert first, start the transport afterwards (the Lua script started playback
  // and then inserted, which races the play head).
  PlaceLoop(tr, guid, st, target_time);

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
  const double next_bar_start = NextGridTime(current_pos);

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

    PlaceLoop(tr, guid, st, sync_position);
  }

  if (!was_playing) {
    SetEditCurPos(orig_cursor, false, false);
    Main_OnCommand(1007, 0);
    S.prev_play_state = 1;
  }

  UpdateArrange();
  Undo_EndBlock("Console Launch 4", -1);
}

// Items on `tr` covering play_pos are made to end on bar_end (never before play_pos).
static void TrimCoveringItems(MediaTrack* tr, double play_pos, double bar_end) {
  const int n = CountTrackMediaItems(tr);
  for (int i = 0; i < n; ++i) {
    MediaItem* item = GetTrackMediaItem(tr, i);
    const double i_start = GetMediaItemInfo_Value(item, "D_POSITION");
    const double i_end = i_start + GetMediaItemInfo_Value(item, "D_LENGTH");
    if (i_start <= play_pos && i_end > play_pos) {
      const double new_len = std::max(bar_end - i_start, play_pos - i_start);
      SetMediaItemInfo_Value(item, "D_LENGTH", new_len);
      ApplyFadeOut(item, new_len);
    }
  }
}

void StopCell(MediaTrack* tr, const std::string& guid) {
  auto it = S.staged.find(guid);
  if (it == S.staged.end()) return;
  Staged& st = it->second;

  if (st.item_len && *st.item_len > 0) {
    // v4.5: same reference point LaunchClip uses (play position while playing,
    // edit cursor while stopped).
    const double ref_pos = IsPlaying() ? GetPlayPosition() : GetCursorPosition();
    // musical stop: the cell ends on the next grid point (not just the end of the bar)
    const double stop_time = NextGridTime(IsPlaying() ? SchedulePos() : GetCursorPosition());
    for (int i = CountTrackMediaItems(tr) - 1; i >= 0; --i) {
      MediaItem* item = GetTrackMediaItem(tr, i);
      const double i_start = GetMediaItemInfo_Value(item, "D_POSITION");
      const double i_end = i_start + GetMediaItemInfo_Value(item, "D_LENGTH");
      if (i_start > ref_pos) {
        // Queued for a later bar but never reached (rapid launch/stop):
        // nothing audible to keep, so delete it instead of orphaning it.
        DeleteTrackMediaItem(tr, item);
      } else if (ref_pos >= i_start && ref_pos <= i_end) {
        // Playing: keep what was heard, trim the unplayed remainder to the bar end.
        const double new_len = std::max(stop_time - i_start, ref_pos - i_start);
        SetMediaItemInfo_Value(item, "D_LENGTH", new_len);
        ApplyFadeOut(item, new_len);
      }
      // else: fully in the past - already played, leave it.
    }
    UpdateArrange();
  }
  st.last_end.reset();
  st.item_len.reset();
  st.native_end.reset();
  st.stopped = true;
}

// Grab = the *selected* clip (item), exactly as it appears, into its own track's cell.
static void GrabClip() {
  MediaItem* item = GetSelectedMediaItem(nullptr, 0);
  if (!item) {
    ShowConsoleMsg("Console Looper: Grab - select a clip first.\n");
    return;
  }
  MediaTrack* tr = GetMediaItem_Track(item);
  MediaItem_Take* take = GetActiveTake(item);
  if (!tr || !take) return;

  PCM_source* src = GetMediaItemTake_Source(take);
  char path[4096] = {0};
  GetMediaSourceFileName(src, path, sizeof(path));
  if (!path[0]) {
    ShowConsoleMsg(
        "Console Looper: can't grab this MIDI item - it isn't backed by a file on disk "
        "(imported .mid files and audio work; in-project MIDI recordings don't).\n");
    return;
  }
  const char* tn = GetTakeName(take);
  std::string name = (tn && *tn) ? tn : "";
  if (name.empty()) {
    const char* slash = strrchr(path, '/');
    name = slash ? slash + 1 : path;
  }

  Staged st;
  st.path = path;
  st.name = name;
  st.is_looping = true;

  // If the clip is a trimmed part of its file, keep exactly that part (offset + length);
  // an untrimmed clip is stored as the plain file, as before.
  const double offs = GetMediaItemTakeInfo_Value(take, "D_STARTOFFS");
  const double len = GetMediaItemInfo_Value(item, "D_LENGTH");
  bool is_qn = false;
  const double src_len = GetMediaSourceLength(src, &is_qn);
  if (!is_qn && src_len > 0 && (offs > 0.001 || len < src_len - 0.001)) {
    st.loop_len = len;
    st.src_offset = offs;
  }
  S.staged[TrackGuid(tr)] = st;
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
  st.loop_len = it->second.loop_len;
  st.src_offset = it->second.src_offset;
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

    // TIMING: a bar-quantised stop fires a few ms *after* the bar line; the Lua
    // then saw "play_pos > bar_start + 0.001" and pushed the cursor/items one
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
        MediaTrack* tr = FindTrackByGuid(kv.first);
        if (tr) {
          for (int i = CountTrackMediaItems(tr) - 1; i >= 0; --i) {
            MediaItem* item = GetTrackMediaItem(tr, i);
            const double i_start = GetMediaItemInfo_Value(item, "D_POSITION");
            const double i_end = i_start + GetMediaItemInfo_Value(item, "D_LENGTH");
            if (quantized) {
              // covering items were already trimmed when the stop was queued;
              // anything queued for the stop bar or later was never heard
              if (i_start >= bar_end_time - 0.001) DeleteTrackMediaItem(tr, item);
            } else if (i_start > play_pos) {
              DeleteTrackMediaItem(tr, item);  // scheduled ahead, never reached (v4.5)
            } else if (i_start <= play_pos && i_end > play_pos) {
              const double new_len = std::max(bar_end_time - i_start, play_pos - i_start);
              SetMediaItemInfo_Value(item, "D_LENGTH", new_len);
              ApplyFadeOut(item, new_len);
            }
          }
        }
        st.last_end.reset();
        st.item_len.reset();
        st.native_end.reset();
        st.stopped = true;
      }
    }

    SetEditCurPos(bar_end_time, true, false);

    // transport genuinely stopped mid-recording: cancel cleanly (v4.5)
    CancelActiveRecording();
    UpdateArrange();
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
// TIMING: items are trimmed to that bar line (and anything queued at/after it is
// removed) *now*, so audio ends sample-accurately on the bar even though the Stop
// command itself can only be issued from the main thread.
static void QueueTransportStop() {
  const double play_pos = GetPlayPosition();
  const double bar_end = NextGridTime(SchedulePos());  // musical stop: next grid point
  S.pending_transport_stop = bar_end;
  for (auto& kv : S.staged) {
    Staged& st = kv.second;
    if (!st.is_looping || st.stopped) continue;
    MediaTrack* tr = FindTrackByGuid(kv.first);
    if (tr) {
      for (int i = CountTrackMediaItems(tr) - 1; i >= 0; --i) {
        MediaItem* item = GetTrackMediaItem(tr, i);
        if (GetMediaItemInfo_Value(item, "D_POSITION") >= bar_end - 0.001)
          DeleteTrackMediaItem(tr, item);
      }
      TrimCoveringItems(tr, play_pos, bar_end);
    }
    st.native_end.reset();  // stop the loop engine from re-extending the item
  }
  UpdateArrange();
}

// ---------------------------------------------------------------------------
// Recording (v4.5: fixed-length quantised record, length from the slider)
// ---------------------------------------------------------------------------
static const int kAutoPunchCmd = 40076;  // Record mode: time selection auto-punch (toggle)
static const int kRepeatCmd = 1068;      // Transport: toggle repeat

static void RestoreRecordToggles() {
  if (S.saved_repeat_state == 1 && GetToggleCommandState(kRepeatCmd) == 0) Main_OnCommand(kRepeatCmd, 0);
  S.saved_repeat_state.reset();
  if (S.saved_auto_punch_state == 1 && GetToggleCommandState(kAutoPunchCmd) == 0)
    Main_OnCommand(kAutoPunchCmd, 0);
  S.saved_auto_punch_state.reset();
}

static void UndoLastRecording() {
  if (S.is_recording_active) {  // still recording: cancel it
    CancelActiveRecording();
    return;
  }
  if (!S.last_recording) {
    ShowConsoleMsg("Console Looper: no recording to undo.\n");
    return;
  }
  const LastRecording lr = *S.last_recording;
  MediaTrack* tr = FindTrackByGuid(lr.guid);
  if (tr) {
    Undo_BeginBlock();
    for (int i = CountTrackMediaItems(tr) - 1; i >= 0; --i) {
      MediaItem* item = GetTrackMediaItem(tr, i);
      MediaItem_Take* take = GetActiveTake(item);
      if (!take) continue;
      char p[4096] = {0};
      GetMediaSourceFileName(GetMediaItemTake_Source(take), p, sizeof(p));
      if (lr.path == p && GetMediaItemInfo_Value(item, "D_POSITION") >= lr.start - 0.001)
        DeleteTrackMediaItem(tr, item);
    }
    UpdateArrange();
    Undo_EndBlock("Console Undo Recording", -1);
  }
  if (lr.prev) {
    Staged old = *lr.prev;
    old.last_end.reset();
    old.item_len.reset();
    old.native_end.reset();
    old.current_item = nullptr;
    old.stopped = true;
    S.staged[lr.guid] = old;
  } else {
    S.staged.erase(lr.guid);
  }
  S.last_recording.reset();
  SaveCellMemory();
}

static void CancelActiveRecording() {
  if (!S.is_recording_active) return;
  if (S.recording_session && S.recording_session->track &&
      ValidatePtr(S.recording_session->track, "MediaTrack*"))
    SetMediaTrackInfo_Value(S.recording_session->track, "I_RECARM", 0);
  RestoreRecordToggles();
  Main_OnCommand(40635, 0);  // Time selection: remove time selection (as v4.5)
  S.is_recording_active = false;
  S.recording_session.reset();
}

static void RecordAutoPunch() {
  MediaTrack* sel = GetSelectedTrack(nullptr, 0);
  if (!sel) return;

  if (!S.is_recording_active) {
    const double start_time = GetNextQuantizedTime();
    const int m = MeasureAt(start_time + 0.0005);
    const double end_time = MeasureStart(m + S.record_bar_length);

    Undo_BeginBlock();
    SetMediaTrackInfo_Value(sel, "I_RECARM", 1);
    SetOnlyTrackSelected(sel);

    if (GetToggleCommandState(kRepeatCmd) == 1) {  // force Repeat off
      S.saved_repeat_state = 1;
      Main_OnCommand(kRepeatCmd, 0);
    } else {
      S.saved_repeat_state = 0;
    }
    if (GetToggleCommandState(kAutoPunchCmd) == 1) {  // force auto-punch off
      S.saved_auto_punch_state = 1;
      Main_OnCommand(kAutoPunchCmd, 0);
    } else {
      S.saved_auto_punch_state = 0;
    }

    RecordSession rs;
    rs.track = sel;
    rs.track_guid = TrackGuid(sel);
    rs.start_time = start_time;
    rs.end_time = end_time;
    rs.waiting_to_start = true;

    if (!IsPlaying()) {
      // TIMING: start the transport just before the bar line so recording is
      // already running when the bar arrives (trimmed to the exact bar later).
      const double pre = start_time - kRecordStartLead;
      SetEditCurPos(pre >= 0.0 ? pre : start_time, false, false);
      Main_OnCommand(1007, 0);  // Play
    }

    S.is_recording_active = true;
    S.recording_session = rs;
    Undo_EndBlock("Console Quantized Record Arm", -1);
  } else if (S.recording_session) {
    RecordSession& rs = *S.recording_session;
    if (rs.waiting_to_start) {
      CancelActiveRecording();  // pressed again while cueing: cancel
    } else if (!rs.manual_stop) {
      // Stop on the next bar line (v4.5 stopped instantly, which left an item
      // longer than the audio it held). Never extends past the set length.
      const double ref = std::max(GetPlayPosition(), rs.start_time);
      const double stop_bar = MeasureStart(MeasureAt(ref + 0.0005) + 1);
      if (stop_bar < rs.end_time) rs.end_time = stop_bar;
      rs.manual_stop = true;
    }
  }
}

static void CheckRecordingComplete() {
  if (!S.is_recording_active || !S.recording_session) return;
  RecordSession& rs = *S.recording_session;
  const double play_pos = GetPlayPosition();

  // PHASE 1: start recording. TIMING: slightly *before* the bar line.
  if (rs.waiting_to_start) {
    if (play_pos >= rs.start_time - kRecordStartLead) {
      rs.waiting_to_start = false;
      if (!IsRecordingState()) Main_OnCommand(1013, 0);  // Transport: Record
    } else {
      return;
    }
  }

  // PHASE 2: stop at the end bar (guard keeps the media past the bar line).
  if (play_pos < rs.end_time + kRecordStopGuard) return;

  Undo_BeginBlock();
  if (IsRecordingState()) Main_OnCommand(1013, 0);

  const RecordSession done = rs;
  MediaTrack* track = done.track;
  if (track && ValidatePtr(track, "MediaTrack*")) {
    SetMediaTrackInfo_Value(track, "I_RECARM", 0);
    SetOnlyTrackSelected(track);

    // the new item: nearest to the start (an older loop covering the region must not win)
    MediaItem* target = nullptr;
    double best = 0.5;
    const int n = CountTrackMediaItems(track);
    for (int i = 0; i < n; ++i) {
      MediaItem* item = GetTrackMediaItem(track, i);
      const double d = std::fabs(GetMediaItemInfo_Value(item, "D_POSITION") - done.start_time);
      if (d < best) { best = d; target = item; }
    }
    if (!target) {
      for (int i = 0; i < n; ++i) {
        MediaItem* item = GetTrackMediaItem(track, i);
        const double p = GetMediaItemInfo_Value(item, "D_POSITION");
        if (p <= done.start_time && p + GetMediaItemInfo_Value(item, "D_LENGTH") >= done.end_time) {
          target = item;
          break;
        }
      }
    }

    if (target) {
      const double item_pos = done.start_time;
      const double item_len = done.end_time - done.start_time;
      const double rec_pos = GetMediaItemInfo_Value(target, "D_POSITION");

      MediaItem_Take* take = GetActiveTake(target);
      if (take) {
        // TIMING: recording began before the bar line - trim the take start onto it.
        double offs = 0.0;
        if (rec_pos < item_pos - 1e-6) {
          double rate = GetMediaItemTakeInfo_Value(take, "D_PLAYRATE");
          if (rate <= 0) rate = 1.0;
          offs = (item_pos - rec_pos) * rate;
        }
        SetMediaItemInfo_Value(target, "D_POSITION", item_pos);
        SetMediaItemTakeInfo_Value(take, "D_STARTOFFS", offs);

        char path[4096] = {0};
        GetMediaSourceFileName(GetMediaItemTake_Source(take), path, sizeof(path));
        const char* tn = GetTakeName(take);

        Staged st;
        st.path = path;
        st.name = (tn && *tn) ? tn : "Recorded Loop";
        st.is_looping = true;
        st.item_len = item_len;
        st.stopped = false;
        st.last_end = item_pos + item_len;
        st.current_item = target;

        // TIMING: the recorded file runs a little past the end bar. The recorded item
        // becomes repetition #1 with a length of exactly the bar count, and the following
        // repetitions are separate items of the same length, so every repeat starts and
        // ends on the bar line (looping the source would repeat at the *file* length).
        SetMediaItemInfo_Value(target, "B_LOOPSRC", 0);
        SetMediaItemInfo_Value(target, "D_LENGTH", item_len);
        if (path[0]) {
          st.loop_len = item_len;
          st.src_offset = offs;
          MediaItem* last = nullptr;
          const int made = AppendRepeats(track, st, item_pos + item_len, kLoopRepeatCount, &last);
          st.native_end = item_pos + item_len * (1 + made);
          if (last) st.current_item = last;
        } else {  // not file-backed: fall back to looping the source as before
          SetMediaItemInfo_Value(target, "B_LOOPSRC", 1);
          SetMediaItemInfo_Value(target, "D_LENGTH", item_len * kLoopRepeatCount);
          st.native_end = item_pos + item_len * kLoopRepeatCount;
        }
        {
          LastRecording lr;
          lr.guid = done.track_guid;
          lr.path = st.path;
          lr.start = item_pos;
          auto prev = S.staged.find(done.track_guid);
          if (prev != S.staged.end()) {
            Staged p = prev->second;
            p.current_item = nullptr;
            lr.prev = p;
          }
          S.last_recording = lr;
        }
        S.staged[done.track_guid] = st;
        SaveCellMemory();
      }
    }
  }

  RestoreRecordToggles();
  S.is_recording_active = false;
  S.recording_session.reset();
  Undo_EndBlock("Console Quantized Record Finish", -1);
  UpdateArrange();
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

// Make REAPER's track list/arrange show a track add/remove immediately (the API
// doesn't refresh them by itself) and move our view without waiting for the next tick.
static void RefreshTrackViews() {
  TrackList_AdjustWindows(false);
  UpdateArrange();
  AutoScroll();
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
  if (id >= 23 && id <= 26) {
    if (id == 23) UndoLastRecording();
    else if (id == 24) S.quant_index = (S.quant_index + 1) % QuantCount();
    else if (id == 25) S.fade_on_launch = !S.fade_on_launch;
    else S.fade_on_stop = !S.fade_on_stop;
    if (id != 23) SettingsChanged();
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
      RefreshTrackViews();
      break;
    }
    case 2: GrabClip(); break;
    case 3: Launch4Visible(); break;
    case 4: Main_OnCommand(40286, 0); AutoScroll(); break;  // Track: Go to previous track
    case 5: {
      const int count = CountTracks(nullptr);
      if (count > 0) {
        DeleteTrack(GetTrack(nullptr, count - 1));
        S.scroll_y = ClampScroll(S.scroll_y);
        RefreshTrackViews();
      }
      break;
    }
    case 6:
      if (sel) {
        S.staged.erase(TrackGuid(sel));
        SaveCellMemory();
      }
      break;
    case 7: RecordAutoPunch(); break;
    case 8: Main_OnCommand(40285, 0); AutoScroll(); break;  // Track: Go to next track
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
