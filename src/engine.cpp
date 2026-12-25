// Console Looper - performance engine.
// Direct port of the non-GUI half of Console_Looper_v4_0.lua. Where behaviour
// was deliberately changed for timing, the change is marked "TIMING:".
#include "cl.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <random>
#include <set>
#include <vector>

namespace cl {

static void CleanupAudition();
static void ProcessRetime();

State S;

double Now() { return time_precise(); }

// ---- MIDI item <-> text helpers -------------------------------------------------------
static std::string B64Encode(const std::string& in) {
  static const char* t = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::string out;
  out.reserve((in.size() + 2) / 3 * 4);
  size_t i = 0;
  for (; i + 2 < in.size(); i += 3) {
    const unsigned v = ((unsigned char)in[i] << 16) | ((unsigned char)in[i + 1] << 8) | (unsigned char)in[i + 2];
    out += t[(v >> 18) & 63]; out += t[(v >> 12) & 63]; out += t[(v >> 6) & 63]; out += t[v & 63];
  }
  if (i + 1 == in.size()) {
    const unsigned v = (unsigned char)in[i] << 16;
    out += t[(v >> 18) & 63]; out += t[(v >> 12) & 63]; out += "==";
  } else if (i + 2 == in.size()) {
    const unsigned v = ((unsigned char)in[i] << 16) | ((unsigned char)in[i + 1] << 8);
    out += t[(v >> 18) & 63]; out += t[(v >> 12) & 63]; out += t[(v >> 6) & 63]; out += '=';
  }
  return out;
}
static std::string B64Decode(const std::string& in) {
  auto val = [](char c) -> int {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
  };
  std::string out;
  unsigned acc = 0;
  int bits = 0;
  for (char c : in) {
    const int v = val(c);
    if (v < 0) continue;
    acc = (acc << 6) | (unsigned)v;
    bits += 6;
    if (bits >= 8) {
      bits -= 8;
      out += (char)((acc >> bits) & 0xFF);
    }
  }
  return out;
}

static std::string ReadItemChunk(MediaItem* item) {
  for (int sz = 1 << 18; sz <= (1 << 26); sz <<= 1) {
    std::string buf((size_t)sz, '\0');
    if (!GetItemStateChunk(item, &buf[0], sz, false)) return std::string();
    const size_t n = strlen(buf.c_str());
    if (n + 1 < (size_t)sz) {
      buf.resize(n);
      return buf;
    }
  }
  return std::string();
}

// Item state to replay: drop the item/take GUIDs (REAPER makes new ones) and the selected flag.
static std::string CleanChunk(const std::string& in) {
  std::string out;
  size_t pos = 0;
  while (pos < in.size()) {
    size_t e = in.find('\n', pos);
    if (e == std::string::npos) e = in.size();
    std::string line = in.substr(pos, e - pos);
    pos = e + 1;
    size_t k = 0;
    while (k < line.size() && (line[k] == ' ' || line[k] == '\t')) ++k;
    const char* l = line.c_str() + k;
    if (strncmp(l, "IGUID ", 6) == 0 || strncmp(l, "GUID ", 5) == 0) continue;
    if (strncmp(l, "SEL ", 4) == 0) line = line.substr(0, k) + "SEL 0";
    out += line;
    out += '\n';
  }
  return out;
}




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
static void SaveSettings();
static void KeepSettings(const std::string& guid, Staged& st);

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

// First grid point at or after pos for a launch quantisation index.
static double NextGridTimeQ(double pos, int qidx) {
  const QuantDef& q = kQuant[std::max(0, std::min(qidx, kQuantCount - 1))];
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
static double NextGridTime(double pos) { return NextGridTimeQ(pos, S.quant_index); }
// Next bar line or bar midpoint (relaunch of a playing clip at the 1 Bar setting)
static double NextHalfBar(double pos) {
  const int m = MeasureAt(pos + 0.0005);
  const double a = MeasureStart(m), b = MeasureStart(m + 1), mid = a + (b - a) / 2.0;
  if (pos <= a + 0.001) return a;
  return pos <= mid + 0.001 ? mid : b;
}
bool CellMissing(const Staged& st) {
  return st.midi_chunk.empty() && !st.path.empty() && file_exists && !file_exists(st.path.c_str());
}
static int EffQuant(const Staged& st) { return st.cs.quant >= 0 ? st.cs.quant : ((S.quant_mode & 1) ? S.quant_index : 0); }
static int StopQuant(const Staged& st) { return st.cs.quant >= 0 ? st.cs.quant : ((S.quant_mode & 2) ? S.quant_index : 0); }
static double BarLenAt(double t) {
  const int m = MeasureAt(t + 0.0005);
  return MeasureStart(m + 1) - MeasureStart(m);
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

void SettingsChanged() { SaveSettings(); }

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
      if (st.playrate) {
        snprintf(key, sizeof(key), "Cell_%d_rate", count);
        snprintf(v, sizeof(v), "%.9f", *st.playrate);
        SetProjExtState(nullptr, kExt, key, v);
      }
    }
    {  // per-clip settings (launch mode, legato, quantise, warp, gain, transpose, follow actions)
      char v[160];
      const ClipSettings& c = st.cs;
      snprintf(v, sizeof(v), "%d %d %d %d %.3f %d %d %d %d %d %d", c.mode, c.legato ? 1 : 0, c.quant, c.warp,
               c.gain_db, c.transpose, c.fa_a, c.fa_b, c.fa_chance, c.fa_bars, c.oneshot ? 1 : 0);
      snprintf(key, sizeof(key), "Cell_%d_cs", count);
      SetProjExtState(nullptr, kExt, key, v);
    }
    if (!st.midi_chunk.empty() && st.midi_len_qn) {  // grabbed MIDI item (base64, in parts)
      char v[64];
      snprintf(key, sizeof(key), "Cell_%d_midiqn", count);
      snprintf(v, sizeof(v), "%.9f", *st.midi_len_qn);
      SetProjExtState(nullptr, kExt, key, v);
      const std::string b64 = B64Encode(st.midi_chunk);
      const size_t kPart = 6000;
      int parts = 0;
      for (size_t o = 0; o < b64.size(); o += kPart, ++parts) {
        snprintf(key, sizeof(key), "Cell_%d_midi_%d", count, parts);
        SetProjExtState(nullptr, kExt, key, b64.substr(o, kPart).c_str());
      }
      snprintf(key, sizeof(key), "Cell_%d_midiparts", count);
      snprintf(v, sizeof(v), "%d", parts);
      SetProjExtState(nullptr, kExt, key, v);
    }
  }
  char cnt[32];
  snprintf(cnt, sizeof(cnt), "%d", count);
  SetProjExtState(nullptr, kExt, "CellCount", cnt);
  SaveSettings();

  for (auto& kv : S.midi_map) {
    char key[64], val[32];
    snprintf(key, sizeof(key), "MIDI_%d", kv.first);
    snprintf(val, sizeof(val), "%d", kv.second);
    SetProjExtState(nullptr, kExt, key, val);
  }
  for (auto& kv : S.note_map) {
    char key[64], val[32];
    snprintf(key, sizeof(key), "NOTE_%d", kv.first);
    snprintf(val, sizeof(val), "%d", kv.second);
    SetProjExtState(nullptr, kExt, key, val);
  }
}

// Launch/stop feel and record length - cheap to write, so sliders can save while dragging.
static void SaveSettings() {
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
    SetProjExtState(nullptr, kExt, "AutoWarp", S.auto_warp ? "1" : "0");
    SetProjExtState(nullptr, kExt, "MidiKeys", S.midi_keys_on ? "1" : "0");
    snprintf(v, sizeof(v), "%d", S.quant_mode);
    SetProjExtState(nullptr, kExt, "QuantMode", v);
    SetProjExtState(nullptr, kExt, "LoopMode", S.audition ? "AUDITION" : "PRINT");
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
    S.fade_in_ms = v[0] ? std::max(0, std::min(atoi(v), 500)) : 0;
    v[0] = 0;
    GetProjExtState(nullptr, kExt, "FadeOutMs", v, sizeof(v));
    S.fade_out_ms = v[0] ? std::max(0, std::min(atoi(v), 500)) : 0;
    v[0] = 0;
    GetProjExtState(nullptr, kExt, "FadeOnLaunch", v, sizeof(v));
    S.fade_on_launch = v[0] ? (v[0] == '1') : true;
    v[0] = 0;
    GetProjExtState(nullptr, kExt, "FadeOnStop", v, sizeof(v));
    S.fade_on_stop = v[0] ? (v[0] == '1') : true;
    v[0] = 0;
    GetProjExtState(nullptr, kExt, "AutoWarp", v, sizeof(v));
    S.auto_warp = v[0] ? (v[0] == '1') : false;  // the script starts with Warp off
    v[0] = 0;
    GetProjExtState(nullptr, kExt, "QuantMode", v, sizeof(v));
    S.quant_mode = v[0] ? (atoi(v) & 3) : 3;
    v[0] = 0;
    GetProjExtState(nullptr, kExt, "LoopMode", v, sizeof(v));
    S.audition = !strcmp(v, "AUDITION");
    v[0] = 0;
    GetProjExtState(nullptr, kExt, "MidiKeys", v, sizeof(v));
    S.midi_keys_on = v[0] ? (v[0] == '1') : true;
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
        {
          char csv[160] = {0};
          snprintf(key, sizeof(key), "Cell_%d_cs", i);
          GetProjExtState(nullptr, kExt, key, csv, sizeof(csv));
          if (csv[0]) {
            ClipSettings c;
            int mode, leg, q, warp, tr, fa, fb, ch, bars;
            double gain;
            int one = 0;
            if (sscanf(csv, "%d %d %d %d %lf %d %d %d %d %d %d", &mode, &leg, &q, &warp, &gain, &tr, &fa, &fb, &ch, &bars, &one) >= 10) {
              c.oneshot = one != 0;
              c.mode = std::max(0, std::min(mode, (int)LM_COUNT - 1));
              c.legato = leg != 0;
              c.quant = std::max(-1, std::min(q, QuantCount() - 1));
              c.warp = std::max(0, std::min(warp, 2));
              c.gain_db = std::max(-24.0, std::min(gain, 12.0));
              c.transpose = std::max(-12, std::min(tr, 12));
              c.fa_a = std::max(0, std::min(fa, (int)FA_COUNT - 1));
              c.fa_b = std::max(0, std::min(fb, (int)FA_COUNT - 1));
              c.fa_chance = std::max(0, std::min(ch, 100));
              c.fa_bars = std::max(0, std::min(bars, 64));
              st.cs = c;
            }
          }
        }
        char mq[64] = {0}, mp[16] = {0};
        snprintf(key, sizeof(key), "Cell_%d_midiqn", i);
        GetProjExtState(nullptr, kExt, key, mq, sizeof(mq));
        snprintf(key, sizeof(key), "Cell_%d_midiparts", i);
        GetProjExtState(nullptr, kExt, key, mp, sizeof(mp));
        if (mq[0] && atoi(mp) > 0) {
          std::string b64;
          for (int p = 0; p < atoi(mp); ++p) {
            char part[8192] = {0};
            snprintf(key, sizeof(key), "Cell_%d_midi_%d", i, p);
            GetProjExtState(nullptr, kExt, key, part, sizeof(part));
            b64 += part;
          }
          st.midi_chunk = B64Decode(b64);
          st.midi_len_qn = atof(mq);
        }
        if (lenv[0] && atof(lenv) > 0) {
          st.loop_len = atof(lenv);
          st.src_offset = atof(offv);
          char ratev[64] = {0};
          snprintf(key, sizeof(key), "Cell_%d_rate", i);
          GetProjExtState(nullptr, kExt, key, ratev, sizeof(ratev));
          if (ratev[0] && atof(ratev) > 0) st.playrate = atof(ratev);
        }
        S.staged[guid] = st;
      }
    }
  }

  for (int i = 0;; ++i) {
    char key[256] = {0}, val[256] = {0};
    if (!EnumProjExtState(nullptr, kExt, i, key, sizeof(key), val, sizeof(val))) break;
    if (strncmp(key, "NOTE_", 5) == 0) {
      const int k = atoi(key + 5);
      if (k > 0) S.note_map[k] = atoi(val);
      continue;
    }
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

  const double span = *st.item_len * (st.cs.oneshot ? 1 : kLoopRepeatCount);
  SetMediaItemInfo_Value(item, "B_LOOPSRC", st.cs.oneshot ? 0 : 1);
  SetMediaItemInfo_Value(item, "D_LENGTH", span);
  st.native_end = target + span;
  st.current_item = item;
}

// ---- auto-warp -------------------------------------------------------------------
// A loop whose natural length doesn't match a whole number of bars at the project tempo
// is time-stretched (take playrate, pitch preserved) so it fits n bars exactly. n is the
// bar count that needs the least stretch; clips that would need a drastic stretch
// (one-shots, non-loops) are left alone.
constexpr double kWarpTolerance = 0.001;  // |rate-1| below this = already matches
constexpr double kWarpMaxRatio = 1.43;    // widest stretch we will apply (~ +-43 % tempo)

struct WarpPlan {
  bool warp = false;
  double D = 0.0;     // stretched length (timeline seconds)
  double rate = 1.0;  // take playrate (source seconds per timeline second)
};

static WarpPlan PlanWarp(double src_sec, double target, const Staged& st) {
  WarpPlan w;
  const bool enabled = st.cs.warp == 2 || (st.cs.warp == 0 && S.auto_warp);
  if (!enabled || src_sec < 0.05) return w;
  const int m = MeasureAt(target + 0.0005);
  const double bar = MeasureStart(m + 1) - MeasureStart(m);
  if (bar <= 0.0) return w;
  static const int kBars[] = {1, 2, 3, 4, 6, 8, 12, 16, 24, 32};
  double best_err = 1e300;
  int best_n = 0;
  for (int n : kBars) {
    const double err = std::fabs(std::log(src_sec / (n * bar)));
    if (err < best_err) { best_err = err; best_n = n; }
  }
  if (best_err > std::log(kWarpMaxRatio)) return w;
  const double rate = src_sec / (best_n * bar);
  if (std::fabs(rate - 1.0) < kWarpTolerance) return w;
  w.warp = true;
  w.D = best_n * bar;
  w.rate = rate;
  return w;
}

static void SetTakeStretch(MediaItem_Take* take, double rate) {
  SetMediaItemTakeInfo_Value(take, "D_PLAYRATE", rate);
  SetMediaItemTakeInfo_Value(take, "B_PPITCH", 1.0);     // preserve pitch
  SetMediaItemTakeInfo_Value(take, "I_PITCHMODE", -1.0);  // project default stretch algorithm
}

static bool IsRepeatMode(const Staged& st) {
  if (!st.is_looping || st.path.empty()) return false;
  return (st.loop_len && *st.loop_len > 0) || (!st.midi_chunk.empty() && st.midi_len_qn && *st.midi_len_qn > 0);
}
static double RepeatStep(const Staged& st) { return st.run_len > 0 ? st.run_len : st.loop_len.value_or(0.0); }

// One loop repetition as its own item of exactly loop_len (so the audio ends on the bar
// no matter how much extra audio the recorded file holds before/after the loop).
static MediaItem* AddLoopItem(MediaTrack* tr, const Staged& st, double pos) {
  MediaItem* item = AddMediaItemToTrack(tr);
  if (!item) return nullptr;
  if (!st.midi_chunk.empty()) {  // MIDI item: replay its state, no stretching
    if (!SetItemStateChunk(item, st.midi_chunk.c_str(), false)) {
      DeleteTrackMediaItem(tr, item);
      return nullptr;
    }
    SetMediaItemInfo_Value(item, "D_POSITION", pos);
    SetMediaItemInfo_Value(item, "D_LENGTH", RepeatStep(st));
    SetMediaItemInfo_Value(item, "B_LOOPSRC", 0);
    SetMediaItemInfo_Value(item, "D_FADEINLEN", 0.0);
    SetMediaItemInfo_Value(item, "D_FADEOUTLEN", 0.0);
    SetMediaItemInfo_Value(item, "B_UISEL", 0.0);
    SetMediaItemInfo_Value(item, "D_VOL", std::pow(10.0, st.cs.gain_db / 20.0));
    // auto-warp: stretch relative to whatever rate the grabbed item already had
    if (std::fabs(st.run_rate - 1.0) > 1e-9) {
      MediaItem_Take* mt = GetActiveTake(item);
      if (mt) {
        double r0 = GetMediaItemTakeInfo_Value(mt, "D_PLAYRATE");
        if (r0 <= 0) r0 = 1.0;
        SetTakeStretch(mt, r0 * st.run_rate);
      }
    }
    UpdateItemInProject(item);
    return item;
  }
  MediaItem_Take* take = AddTakeToMediaItem(item);
  PCM_source* src = take ? PCM_Source_CreateFromFile(st.path.c_str()) : nullptr;
  if (!take || !src) {
    DeleteTrackMediaItem(tr, item);
    return nullptr;
  }
  GetSetMediaItemTakeInfo(take, "P_SOURCE", src);  // item takes ownership
  const double len = st.run_len > 0 ? st.run_len : st.loop_len.value_or(0.0);
  const double rate = st.run_len > 0 ? st.run_rate : st.playrate.value_or(1.0);
  SetMediaItemInfo_Value(item, "D_POSITION", pos);
  SetMediaItemInfo_Value(item, "D_LENGTH", len);
  SetMediaItemInfo_Value(item, "B_LOOPSRC", 0);
  SetMediaItemInfo_Value(item, "D_FADEINLEN", 0.0);   // fades only where we ask for them
  SetMediaItemInfo_Value(item, "D_FADEOUTLEN", 0.0);
  SetMediaItemTakeInfo_Value(take, "D_STARTOFFS", st.src_offset.value_or(0.0));
  if (std::fabs(rate - 1.0) > 1e-9) SetTakeStretch(take, rate);
  SetMediaItemInfo_Value(item, "D_VOL", std::pow(10.0, st.cs.gain_db / 20.0));
  if (st.cs.transpose != 0) SetMediaItemTakeInfo_Value(take, "D_PITCH", (double)st.cs.transpose);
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
    const double step = RepeatStep(st);
    MediaItem* it = AddLoopItem(tr, st, from + i * step);
    if (!it) break;
    if (last) *last = it;
    ++made;
  }
  return made;
}

// Places a loop on `tr` at `target` and arms the cell state (plain file or repeat-mode).
// Follow actions count their time from the moment a clip starts.
static void ArmFollow(Staged& st, double target) {
  st.fa_armed = false;
  st.fa_chain_guid.clear();
  const ClipSettings& c = st.cs;
  if (c.fa_bars > 0 && (c.fa_a != FA_NONE || c.fa_b != FA_NONE)) {
    st.fa_due = target + c.fa_bars * BarLenAt(target);
    st.fa_armed = true;
  }
}

// Start the first repetition part-way into the loop (legato): trim its left edge by `ph`.
static void TrimItemLeft(MediaItem* item, const Staged& st, double new_start, double old_end, double ph) {
  if (!st.midi_chunk.empty()) {
    MIDI_SetItemExtents(item, TimeMap2_timeToQN(nullptr, new_start), TimeMap2_timeToQN(nullptr, old_end));
    return;
  }
  MediaItem_Take* take = GetActiveTake(item);
  if (!take) return;
  SetMediaItemTakeInfo_Value(take, "D_STARTOFFS", GetMediaItemTakeInfo_Value(take, "D_STARTOFFS") + ph * st.run_rate);
  SetMediaItemInfo_Value(item, "D_POSITION", new_start);
  SetMediaItemInfo_Value(item, "D_LENGTH", old_end - new_start);
}

// `phase` = seconds into the loop to start at (legato); 0 = from the beginning.
static bool PlaceLoopItems(MediaTrack* tr, const std::string& guid, Staged& st, double target, double phase) {
  // Legato needs to start mid-loop, which plain looped-source cells can't do: store the clip
  // as a repeat-mode loop of the whole file instead (it sounds the same).
  if (phase > 0.001 && !IsRepeatMode(st) && !st.path.empty() && st.midi_chunk.empty()) {
    PCM_source* src = PCM_Source_CreateFromFile(st.path.c_str());
    if (src) {
      bool is_qn = false;
      const double len = GetMediaSourceLength(src, &is_qn);
      PCM_Source_Destroy(src);
      if (!is_qn && len > 0.05) {
        st.loop_len = len;
        st.src_offset = 0.0;
      }
    }
  }

  if (IsRepeatMode(st)) {
    SetOnlyTrackSelected(tr);
    SetEditCurPos(target, false, false);
    // auto-warp: fit the loop's source length onto whole bars at the current tempo
    // (audio, MIDI files and grabbed MIDI items alike).
    double src_sec;
    if (!st.midi_chunk.empty()) {  // grabbed MIDI item: its length in quarter notes at this tempo
      const double qn0 = TimeMap2_timeToQN(nullptr, target);
      src_sec = TimeMap2_QNToTime(nullptr, qn0 + *st.midi_len_qn) - target;
    } else {
      src_sec = *st.loop_len * st.playrate.value_or(1.0);
    }
    const WarpPlan w = PlanWarp(src_sec, target, st);
    if (w.warp) {
      st.run_len = w.D;
      st.run_rate = w.rate;
      st.warp_rate = w.rate;
    } else {
      st.run_len = !st.midi_chunk.empty() ? src_sec : *st.loop_len;
      st.run_rate = !st.midi_chunk.empty() ? 1.0 : st.playrate.value_or(1.0);
      st.warp_rate.reset();
    }
    const double step = RepeatStep(st);
    double ph = phase > 0.0 ? std::fmod(phase, step) : 0.0;
    if (ph < 0.0005) ph = 0.0;
    const double first_pos = target - ph;

    MediaItem* first = AddLoopItem(tr, st, first_pos);
    if (!first) return false;
    if (ph > 0.0) TrimItemLeft(first, st, target, first_pos + step, ph);
    MediaItem* last = first;
    const int made = 1 + AppendRepeats(tr, st, first_pos + step, st.cs.oneshot ? 0 : kLoopRepeatCount - 1, &last);
    ApplyFadeIn(first);  // fade-in on the first repetition only

    st.item_len = step;
    st.last_end = target + step - ph;
    st.stopped = false;
    S.last_launched_guid = guid;
    st.native_end = first_pos + step * made;
    st.current_item = last;
    ArmFollow(st, target);
    return true;
  }

  MediaItem* item = InsertClipAt(tr, st.path, target);
  if (!item) return false;
  // auto-warp: the inserted item's length is the clip's natural length (a MIDI file's length
  // in quarter notes at this tempo). Stretch so one pass is a whole number of bars; the
  // looped source then repeats at exactly that length.
  MediaItem_Take* new_take = GetActiveTake(item);
  const WarpPlan w = PlanWarp(GetMediaItemInfo_Value(item, "D_LENGTH"), target, st);
  st.warp_rate.reset();
  if (w.warp) {
    MediaItem_Take* take = new_take;
    if (take) {
      SetTakeStretch(take, w.rate);
      SetMediaItemInfo_Value(item, "D_LENGTH", w.D);
      st.warp_rate = w.rate;
    }
  }
  ArmLoopItem(st, guid, item, target);
  SetMediaItemInfo_Value(item, "D_FADEOUTLEN", 0.0);
  SetMediaItemInfo_Value(item, "D_VOL", std::pow(10.0, st.cs.gain_db / 20.0));
  if (new_take && st.cs.transpose != 0) SetMediaItemTakeInfo_Value(new_take, "D_PITCH", (double)st.cs.transpose);
  ApplyFadeIn(item);
  ArmFollow(st, target);
  return true;
}

static bool PlaceLoop(MediaTrack* tr, const std::string& guid, Staged& st, double target, double phase = 0.0) {
  std::set<MediaItem*> before;
  for (int i = 0; i < CountTrackMediaItems(tr); ++i) before.insert(GetTrackMediaItem(tr, i));
  if (!PlaceLoopItems(tr, guid, st, target, phase)) return false;
  st.anchor_qn = TimeMap2_timeToQN(nullptr, target - std::max(0.0, phase));
  if (S.audition)
    for (int i = 0; i < CountTrackMediaItems(tr); ++i) {
      MediaItem* item = GetTrackMediaItem(tr, i);
      if (!before.count(item)) st.audition_items.push_back(item);
    }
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
    if (st.cs.oneshot && st.last_end && !st.stopped && play_pos >= *st.last_end && !st.fa_armed) {
      st.stopped = true;  // a one-shot plays once
      continue;
    }
    if (st.is_looping && !st.cs.oneshot && st.last_end && st.item_len && *st.item_len > 0 && !st.stopped) {
      while (play_pos > *st.last_end) *st.last_end += *st.item_len;
    }

    if (!(st.is_looping && !st.cs.oneshot && st.native_end && !st.stopped && st.item_len && *st.item_len > 0)) continue;
    if (play_pos <= (*st.native_end - kLoopLookahead)) continue;

    MediaTrack* tr = FindTrackByGuid(kv.first);
    if (!tr) continue;  // muted tracks keep looping, as in the script

    if (IsRepeatMode(st)) {
      MediaItem* last = nullptr;
      const int made = AppendRepeats(tr, st, *st.native_end, kLoopRepeatCount, &last);
      if (made > 0) {
        *st.native_end += RepeatStep(st) * made;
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
// ---- cutting a track's loop at a point in time ---------------------------------------
// Ends every item of the track at T: items starting at/after T are removed, the item crossing
// T is trimmed there (never lengthened) with the fade-out. Works for single looped items and
// for back-to-back repetitions alike.
static void CutTrackAt(MediaTrack* tr, double T) {
  for (int i = CountTrackMediaItems(tr) - 1; i >= 0; --i) {
    MediaItem* item = GetTrackMediaItem(tr, i);
    const double i_start = GetMediaItemInfo_Value(item, "D_POSITION");
    const double i_end = i_start + GetMediaItemInfo_Value(item, "D_LENGTH");
    if (i_start >= T - 0.001) {
      DeleteTrackMediaItem(tr, item);
    } else if (i_end > T) {
      const double new_len = T - i_start;
      SetMediaItemInfo_Value(item, "D_LENGTH", new_len);
      ApplyFadeOut(item, new_len);
    }
  }
}

// Seconds into the current pass of a playing cell at time t (used by legato).
static double PhaseAt(const std::string& src_guid, double t) {
  auto it = S.staged.find(src_guid);
  if (it == S.staged.end()) return 0.0;
  const Staged& a = it->second;
  if (a.stopped || !a.last_end || !a.item_len || *a.item_len <= 0) return 0.0;
  const double pass_start = *a.last_end - *a.item_len;
  double ph = std::fmod(t - pass_start, *a.item_len);
  if (ph < 0) ph += *a.item_len;
  return ph;
}

// Ableton-style relaunch: restart the cell from its beginning (or, legato, at `phase`) at `target`.
// The old pass is cut exactly there with a fade-out.
static void RelaunchAt(MediaTrack* tr, const std::string& guid, Staged& st, double target, double phase) {
  Undo_BeginBlock();
  CutTrackAt(tr, target);
  st.last_end.reset();
  st.item_len.reset();
  st.native_end.reset();
  st.stopped = true;
  PlaceLoop(tr, guid, st, target, phase);
  UpdateArrange();
  Undo_EndBlock("Console Relaunch", -1);
}

void LaunchClip(MediaTrack* tr, const std::string& guid) {
  auto it = S.staged.find(guid);
  if (it == S.staged.end() || it->second.path.empty()) return;
  Staged& st = it->second;
  if (CellMissing(st)) return;  // never cut a playing loop for a file that is gone
  const int qidx = EffQuant(st);

  if (st.last_end && st.is_looping && !st.stopped) {
    if (!IsPlaying()) return;
    if (st.cs.legato) return;  // legato: re-launching the clip that is playing changes nothing
    RelaunchAt(tr, guid, st, qidx == 4 ? NextHalfBar(SchedulePos()) : NextGridTimeQ(SchedulePos(), qidx), 0.0);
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
  if (!queued_after_items) target_time = NextGridTimeQ(current_pos, qidx);

  if (st.last_end) {
    const double scheduled_start = *st.last_end - st.item_len.value_or(0.0);
    if (std::fabs(target_time - scheduled_start) < 0.001) return;
  }

  // legato: take over at the phase of the clip that was launched last (and is still playing)
  double phase = 0.0;
  if (st.cs.legato && was_playing && !S.last_launched_guid.empty() && S.last_launched_guid != guid)
    phase = PhaseAt(S.last_launched_guid, target_time);

  Undo_BeginBlock();

  // TIMING: insert first, start the transport afterwards (the Lua script started playback
  // and then inserted, which races the play head).
  PlaceLoop(tr, guid, st, target_time, phase);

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

// Stops one cell at time T. A follow-action hand-over that was already scheduled but hasn't
// started yet is cancelled with it (the clip it would have launched is stopped too).
static void StopCellAt(MediaTrack* tr, const std::string& guid, double T) {
  auto it = S.staged.find(guid);
  if (it == S.staged.end()) return;
  Staged& st = it->second;

  if (st.item_len && *st.item_len > 0) {
    CutTrackAt(tr, T);  // keeps what was heard, trims the rest to the grid point (with fade-out)
    UpdateArrange();
  }
  const std::string chain = st.fa_chain_guid;
  const double chain_time = st.fa_chain_time;
  st.last_end.reset();
  st.item_len.reset();
  st.native_end.reset();
  st.stopped = true;
  st.fa_armed = false;
  st.fa_chain_guid.clear();

  if (!chain.empty() && chain_time > T - 0.001) {
    auto b = S.staged.find(chain);
    MediaTrack* tb = FindTrackByGuid(chain);
    if (b != S.staged.end() && tb && !b->second.stopped) StopCellAt(tb, chain, chain_time);
  }
}

void StopCell(MediaTrack* tr, const std::string& guid) {
  auto it = S.staged.find(guid);
  if (it == S.staged.end()) return;
  // musical stop: the cell ends on the next grid point of its own quantise setting
  const double ref = IsPlaying() ? SchedulePos() : GetCursorPosition();
  StopCellAt(tr, guid, NextGridTimeQ(ref, StopQuant(it->second)));
}

// ---- follow actions ---------------------------------------------------------------------
constexpr double kFollowLead = 0.6;  // act this long before the follow time, timestamped exactly on it

const char* FollowActionLabel(int i) {
  static const char* n[FA_COUNT] = {"None", "Stop", "Play Again", "Previous", "Next", "First", "Last", "Any", "Other"};
  return n[std::max(0, std::min(i, (int)FA_COUNT - 1))];
}
const char* LaunchModeLabel(int i) {
  static const char* n[LM_COUNT] = {"Trigger", "Gate", "Toggle", "Repeat"};
  return n[std::max(0, std::min(i, (int)LM_COUNT - 1))];
}

static std::mt19937& Rng() {
  static std::mt19937 r((unsigned)(time_precise() * 1000.0));
  return r;
}

// Cells that hold a clip, in track order.
static std::vector<std::string> ClipCellsInOrder() {
  std::vector<std::string> v;
  const int n = CountTracks(nullptr);
  for (int i = 0; i < n; ++i) {
    const std::string g = TrackGuid(GetTrack(nullptr, i));
    auto it = S.staged.find(g);
    if (it != S.staged.end() && !it->second.path.empty()) v.push_back(g);
  }
  return v;
}

static void FireFollowAction(const std::string& guid, Staged& st, double due) {
  MediaTrack* tr_a = FindTrackByGuid(guid);
  if (!tr_a) return;
  const int roll = (int)(Rng()() % 100);
  const int act = roll < st.cs.fa_chance ? st.cs.fa_a : st.cs.fa_b;
  if (act == FA_NONE) return;

  const auto order = ClipCellsInOrder();
  const int n = (int)order.size();
  int idx = -1;
  for (int i = 0; i < n; ++i)
    if (order[i] == guid) { idx = i; break; }

  std::string target;
  switch (act) {
    case FA_STOP: StopCellAt(tr_a, guid, due); return;
    case FA_AGAIN: target = guid; break;
    case FA_NEXT: if (n) target = order[(idx + 1 + n) % n]; break;
    case FA_PREV: if (n) target = order[(idx - 1 + n) % n]; break;
    case FA_FIRST: if (n) target = order.front(); break;
    case FA_LAST: if (n) target = order.back(); break;
    case FA_ANY: if (n) target = order[Rng()() % n]; break;
    case FA_OTHER:
      if (n > 1) {
        do { target = order[Rng()() % n]; } while (target == guid);
      } else {
        target = guid;
      }
      break;
    default: return;
  }
  if (target.empty()) return;

  // automatic launches must not move the user's track selection or edit cursor
  MediaTrack* keep_sel = GetSelectedTrack(nullptr, 0);
  const double keep_cursor = GetCursorPosition();

  if (target == guid) {  // play again
    RelaunchAt(tr_a, guid, st, due, 0.0);
  } else {
    auto bit = S.staged.find(target);
    MediaTrack* tr_b = FindTrackByGuid(target);
    if (bit != S.staged.end() && tr_b) {
      Staged& b = bit->second;
      const double phase = b.cs.legato ? PhaseAt(guid, due) : 0.0;  // before A is reset
      CutTrackAt(tr_a, due);  // A ends exactly where B begins
      st.last_end.reset();
      st.item_len.reset();
      st.native_end.reset();
      st.stopped = true;
      st.fa_armed = false;
      const bool b_playing = b.last_end && b.is_looping && !b.stopped;
      if (b_playing) RelaunchAt(tr_b, target, b, due, phase);
      else PlaceLoop(tr_b, target, b, due, phase);
      st.fa_chain_guid = target;
      st.fa_chain_time = due;
      UpdateArrange();
    }
  }
  if (keep_sel) SetOnlyTrackSelected(keep_sel);
  SetEditCurPos(keep_cursor, false, false);
}

static void ProcessFollowActions() {
  if (!IsPlaying()) return;
  const double head = GetPlayPosition2();
  for (auto& kv : S.staged) {
    Staged& st = kv.second;
    if (!st.fa_armed || st.stopped) continue;
    if (head + kFollowLead < st.fa_due) continue;
    st.fa_armed = false;
    double due = st.fa_due;
    const double earliest = SchedulePos();
    if (due < earliest) due = NextGridTimeQ(earliest, EffQuant(st));  // missed it: next grid point
    FireFollowAction(kv.first, st, due);
  }
}

// ---- launch modes -------------------------------------------------------------------------
static int RepeatQuant(const Staged& st) {
  const int q = EffQuant(st);
  return q == 0 ? 1 : q;  // "None" would retrigger continuously: use 1/8
}

void Engine_CellPress(MediaTrack* tr, const std::string& guid) {
  auto it = S.staged.find(guid);
  if (it == S.staged.end()) return;
  Staged& st = it->second;
  const bool playing_cell = st.last_end && st.is_looping && !st.stopped;
  switch (st.cs.mode) {
    case LM_TOGGLE:
      if (playing_cell) StopCell(tr, guid);
      else LaunchClip(tr, guid);
      break;
    case LM_GATE:
      S.held_guid = guid;
      if (!playing_cell) LaunchClip(tr, guid);
      break;
    case LM_REPEAT: {
      S.repeat_guid = guid;
      const int q = RepeatQuant(st);
      const double first = NextGridTimeQ(SchedulePos(), q);
      LaunchClip(tr, guid);
      S.repeat_next = NextGridTimeQ(first + 0.001, q);
      break;
    }
    default: LaunchClip(tr, guid); break;
  }
}

void Engine_CellRelease(const std::string& guid) {
  const bool gate = (S.held_guid == guid);
  const bool rep = (S.repeat_guid == guid);
  if (gate) S.held_guid.clear();
  if (rep) S.repeat_guid.clear();
  if (gate || rep) {
    MediaTrack* tr = FindTrackByGuid(guid);
    if (tr) StopCell(tr, guid);
  }
}

static void ProcessRepeat() {
  if (S.repeat_guid.empty() || !IsPlaying()) return;
  auto it = S.staged.find(S.repeat_guid);
  MediaTrack* tr = FindTrackByGuid(S.repeat_guid);
  if (it == S.staged.end() || !tr) {
    S.repeat_guid.clear();
    return;
  }
  Staged& st = it->second;
  const int q = RepeatQuant(st);
  const double head = SchedulePos();
  if (S.repeat_next < head) S.repeat_next = NextGridTimeQ(head, q);
  for (int guard = 0; guard < 8 && head + 0.3 >= S.repeat_next; ++guard) {
    RelaunchAt(tr, S.repeat_guid, st, S.repeat_next, 0.0);
    S.repeat_next = NextGridTimeQ(S.repeat_next + 0.001, q);
  }
}

void Engine_StopAll() {
  S.held_guid.clear();
  S.repeat_guid.clear();
  for (auto& kv : S.staged) {
    Staged& st = kv.second;
    if (st.stopped && !st.last_end) continue;
    MediaTrack* tr = FindTrackByGuid(kv.first);
    if (tr) StopCell(tr, kv.first);
  }
  UpdateArrange();
}

// Grab = the selected clip (item), exactly as it appears, into the *selected track's* cell
// (falls back to the clip's own track). Audio keeps its trim/stretch; in-project MIDI items
// are copied whole, so they can be pulled from the arrangement into any cell without dragging.
static void GrabClip() {
  MediaItem* item = GetSelectedMediaItem(nullptr, 0);
  if (!item) {
    ShowConsoleMsg("Console Looper: Grab - select a clip first.\n");
    return;
  }
  MediaTrack* tr = GetSelectedTrack(nullptr, 0);
  if (!tr) tr = GetMediaItem_Track(item);
  MediaItem_Take* take = GetActiveTake(item);
  if (!tr || !take) return;

  const char* tn = GetTakeName(take);
  std::string name = (tn && *tn) ? tn : "";

  if (TakeIsMIDI(take)) {
    const std::string chunk = ReadItemChunk(item);
    if (chunk.empty()) {
      ShowConsoleMsg("Console Looper: couldn't read that MIDI item.\n");
      return;
    }
    const double pos = GetMediaItemInfo_Value(item, "D_POSITION");
    const double len = GetMediaItemInfo_Value(item, "D_LENGTH");
    const double qn = TimeMap2_timeToQN(nullptr, pos + len) - TimeMap2_timeToQN(nullptr, pos);
    if (qn <= 0) return;
    Staged st;
    st.path = "(MIDI item)";  // marks the cell as loaded; the data lives in midi_chunk
    st.name = name.empty() ? "MIDI" : name;
    st.is_looping = true;
    st.midi_chunk = CleanChunk(chunk);
    st.midi_len_qn = qn;
    KeepSettings(TrackGuid(tr), st);
    S.staged[TrackGuid(tr)] = st;
    SaveCellMemory();
    return;
  }

  PCM_source* src = GetMediaItemTake_Source(take);
  char path[4096] = {0};
  GetMediaSourceFileName(src, path, sizeof(path));
  if (!path[0]) {
    ShowConsoleMsg("Console Looper: can't grab this item - it isn't backed by a file on disk.\n");
    return;
  }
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
  double rate = GetMediaItemTakeInfo_Value(take, "D_PLAYRATE");
  if (rate <= 0) rate = 1.0;
  bool is_qn = false;
  const double src_len = GetMediaSourceLength(src, &is_qn);
  const bool stretched = std::fabs(rate - 1.0) > 1e-6;
  if (!is_qn && src_len > 0 && (offs > 0.001 || len * rate < src_len - 0.001 || stretched)) {
    st.loop_len = len;
    st.src_offset = offs;
    if (stretched) st.playrate = rate;
  }
  KeepSettings(TrackGuid(tr), st);
  S.staged[TrackGuid(tr)] = st;
  SaveCellMemory();
}

static void KeepSettings(const std::string& guid, Staged& st) {
  auto old = S.staged.find(guid);
  if (old != S.staged.end()) st.cs = old->second.cs;
}

void AssignFileToCell(const std::string& guid, const char* path) {
  const char* slash = strrchr(path, '/');
  const char* bslash = strrchr(path, '\\');
  const char* base = slash ? slash + 1 : (bslash ? bslash + 1 : path);
  Staged st;
  st.path = path;
  st.name = base;
  st.is_looping = true;
  KeepSettings(guid, st);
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
  st.playrate = it->second.playrate;
  st.midi_chunk = it->second.midi_chunk;
  st.midi_len_qn = it->second.midi_len_qn;
  st.cs = it->second.cs;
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
          if (quantized) {
            CutTrackAt(tr, bar_end_time);  // already trimmed when the stop was queued; drops late arrivals
          } else {
            for (int i = CountTrackMediaItems(tr) - 1; i >= 0; --i) {
              MediaItem* item = GetTrackMediaItem(tr, i);
              const double i_start = GetMediaItemInfo_Value(item, "D_POSITION");
              const double i_len = GetMediaItemInfo_Value(item, "D_LENGTH");
              if (i_start > play_pos) {
                DeleteTrackMediaItem(tr, item);  // scheduled ahead, never reached (v4.5)
              } else if (i_start + i_len > play_pos) {
                // heard up to the stop: end the item on the bar line (never lengthen it)
                const double new_len = std::min(i_len, std::max(bar_end_time - i_start, play_pos - i_start));
                SetMediaItemInfo_Value(item, "D_LENGTH", new_len);
                ApplyFadeOut(item, new_len);
              }
            }
          }
        }
        st.last_end.reset();
        st.item_len.reset();
        st.native_end.reset();
        st.stopped = true;
      }
      st.fa_armed = false;
      st.fa_chain_guid.clear();
    }
    S.held_guid.clear();
    S.repeat_guid.clear();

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

// Queue a transport stop on the next grid point.
// TIMING: items are trimmed to that point (and anything queued at/after it is removed) *now*,
// so audio ends sample-accurately even though the Stop command itself can only be issued
// from the main thread.
static void QueueTransportStop() {
  const double stop_at = NextGridTime(SchedulePos());  // musical stop: next grid point
  S.pending_transport_stop = stop_at;
  for (auto& kv : S.staged) {
    Staged& st = kv.second;
    if (!st.is_looping || st.stopped) continue;
    MediaTrack* tr = FindTrackByGuid(kv.first);
    if (tr) CutTrackAt(tr, stop_at);
    st.native_end.reset();  // stop the loop engine from re-extending the item
    st.fa_armed = false;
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

static void CommitRecorded(const std::string& guid, Staged& st, double start, bool midi) {
  LastRecording lr;
  lr.guid = guid;
  lr.path = st.path;
  lr.start = start;
  lr.is_midi = midi;
  auto prev = S.staged.find(guid);
  if (prev != S.staged.end()) {
    Staged p = prev->second;
    p.current_item = nullptr;
    lr.prev = p;
    st.cs = p.cs;  // the cell keeps its clip settings
  }
  S.last_recording = lr;
  S.staged[guid] = st;
  SaveCellMemory();
}

// A recorded MIDI item (e.g. from the virtual keyboard): trim it onto the exact bars with
// REAPER's own MIDI extents (no offset maths), keep the whole item as the cell's content and
// continue with back-to-back repetitions - the same exact-length scheme as audio.
static void FinishMidiRecording(const RecordSession& done, MediaTrack* track, MediaItem* target,
                                double item_pos, double item_len) {
  const double qs = TimeMap2_timeToQN(nullptr, item_pos);
  const double qe = TimeMap2_timeToQN(nullptr, done.end_time);
  MIDI_SetItemExtents(target, qs, qe);
  SetMediaItemInfo_Value(target, "B_LOOPSRC", 0);
  SetMediaItemInfo_Value(target, "D_FADEINLEN", 0.0);
  SetMediaItemInfo_Value(target, "D_FADEOUTLEN", 0.0);
  const std::string chunk = ReadItemChunk(target);
  if (chunk.empty()) return;
  MediaItem_Take* take = GetActiveTake(target);
  const char* tn = take ? GetTakeName(take) : nullptr;

  Staged st;
  st.path = "(MIDI item)";
  st.name = (tn && *tn) ? tn : "Recorded MIDI";
  st.is_looping = true;
  st.midi_chunk = CleanChunk(chunk);
  st.midi_len_qn = qe - qs;
  st.run_len = item_len;
  st.run_rate = 1.0;
  st.item_len = item_len;
  st.last_end = item_pos + item_len;
  st.stopped = false;
  MediaItem* last = target;
  const int made = AppendRepeats(track, st, item_pos + item_len, kLoopRepeatCount, &last);
  st.native_end = item_pos + item_len * (1 + made);
  st.current_item = last;
  CommitRecorded(done.track_guid, st, item_pos, true);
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
      if (GetMediaItemInfo_Value(item, "D_POSITION") < lr.start - 0.001) continue;
      if (lr.is_midi) {
        if (TakeIsMIDI(take)) DeleteTrackMediaItem(tr, item);
        continue;
      }
      char p[4096] = {0};
      GetMediaSourceFileName(GetMediaItemTake_Source(take), p, sizeof(p));
      if (lr.path == p) DeleteTrackMediaItem(tr, item);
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
  if (!S.is_recording_active && S.audition) {
    ShowConsoleMsg("CONSOLE LOOPER: SWITCH TO PRINT MODE TO RECORD PERMANENT LOOPS TO THE GRID.\n");
    return;
  }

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
      if (take && TakeIsMIDI(take)) {
        FinishMidiRecording(done, track, target, item_pos, item_len);
      } else if (take) {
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
          st.run_len = item_len;
          st.run_rate = 1.0;
          MediaItem* last = nullptr;
          const int made = AppendRepeats(track, st, item_pos + item_len, kLoopRepeatCount, &last);
          st.native_end = item_pos + item_len * (1 + made);
          if (last) st.current_item = last;
        } else {  // not file-backed: fall back to looping the source as before
          SetMediaItemInfo_Value(target, "B_LOOPSRC", 1);
          SetMediaItemInfo_Value(target, "D_LENGTH", item_len * kLoopRepeatCount);
          st.native_end = item_pos + item_len * kLoopRepeatCount;
        }
        CommitRecorded(done.track_guid, st, item_pos, false);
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
// ---- direct MIDI input ------------------------------------------------------------------
// Notes and CCs are read from REAPER's MIDI input history, so they work with the virtual MIDI
// keyboard and with hardware alike - no Action List mapping needed. Mapping is by note number
// (not by velocity, which is what the old "MIDI/OSC input" action used).
static MidiRecentFn g_midi_recent = nullptr;
void Engine_SetMidiRecentApi(MidiRecentFn fn) { g_midi_recent = fn; }

static int NoteKey(int type, int d1) { return (type << 8) | d1; }

static const char* NoteName(int n) {
  static char b[16];
  static const char* names[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
  snprintf(b, sizeof(b), "%s%d", names[((n % 12) + 12) % 12], n / 12 - 1);  // REAPER: 60 = C4
  return b;
}

static void HandleMidiKey(int type, int d1, bool pressed) {
  const int key = NoteKey(type, d1);
  if (S.learn_mode && S.learn_target > 0) {
    if (!pressed) return;
    if (S.learn_target == 23 && type != 0xB0) return;  // the scrollbar needs a knob or fader
    for (auto i = S.note_map.begin(); i != S.note_map.end();) i = i->second == S.learn_target ? S.note_map.erase(i) : std::next(i);
    S.note_map[key] = S.learn_target;
    SaveCellMemory();
    char msg[200];
    if (type == 0xB0) snprintf(msg, sizeof(msg), "Mapped MIDI CC %d to %s\n", d1, S.learn_label.c_str());
    else snprintf(msg, sizeof(msg), "Mapped MIDI note %d (%s) to %s\n", d1, NoteName(d1), S.learn_label.c_str());
    ShowConsoleMsg(msg);
    S.learn_mode = false;
    S.learn_target = -1;
    return;
  }
  if (!S.midi_keys_on || S.is_recording_active) return;  // keep playing the keyboard while recording
  auto it = S.note_map.find(key);
  if (it == S.note_map.end()) return;
  const int id = it->second;
  if (pressed) {
    Engine_DoAction(id);
  } else if (id >= 13 && id <= 16) {
    Engine_DoActionRelease(id);  // Gate / Repeat launch modes
  }
}

static void ProcessMidiInput() {
  if (!g_midi_recent) return;
  struct Ev { unsigned char st, d1, d2; };
  std::vector<Ev> evs;
  unsigned newest = S.last_midi_seq;
  for (int idx = 0; idx < 64; ++idx) {
    char buf[64];
    int sz = (int)sizeof(buf), ts = 0, dev = 0, loop = 0;
    double pp = 0.0;
    const int seq = g_midi_recent(idx, buf, &sz, &ts, &dev, &pp, &loop);
    if (!seq) break;
    if ((int)((unsigned)seq - S.last_midi_seq) <= 0) break;  // already handled
    if (idx == 0) newest = (unsigned)seq;
    if (sz >= 3) evs.push_back({(unsigned char)buf[0], (unsigned char)buf[1], (unsigned char)buf[2]});
  }
  S.last_midi_seq = newest;
  for (size_t i = evs.size(); i-- > 0;) {  // oldest first
    const int type = evs[i].st & 0xF0;
    const int d1 = evs[i].d1, d2 = evs[i].d2;
    if (type == 0x90 && d2 > 0) HandleMidiKey(0x90, d1, true);
    else if (type == 0x80 || (type == 0x90 && d2 == 0)) HandleMidiKey(0x90, d1, false);
    else if (type == 0xB0) {
      auto m = S.note_map.find(NoteKey(0xB0, d1));
      if (S.midi_keys_on && !S.learn_mode && m != S.note_map.end() && m->second == 23)
        S.scroll_y = std::floor(d2 / 127.0 * std::max(0, CountTracks(nullptr) - kViewLimit) + 0.5);
      else
        HandleMidiKey(0xB0, d1, d2 > 0 || (S.learn_mode && S.learn_target == 23));
    }
  }
}

void Engine_QuickMapKeys() {
  static const int launch[4] = {60, 62, 64, 65};  // C D E F  -> launch cells 1-4
  static const int stop[4] = {67, 69, 71, 72};    // G A B C  -> stop cells 1-4
  for (int i = 0; i < 4; ++i) {
    S.note_map[NoteKey(0x90, launch[i])] = 13 + i;
    S.note_map[NoteKey(0x90, stop[i])] = 17 + i;
  }
  S.note_map[NoteKey(0x90, 74)] = 28;  // D (next octave) -> stop all clips
  SaveCellMemory();
  ShowConsoleMsg("Console Looper: MIDI keys mapped - C4 D4 E4 F4 launch cells 1-4, G4 A4 B4 C5 stop cells 1-4, D5 stops all.\n");
}

void Engine_ClearKeyMap() {
  S.note_map.clear();
  SaveCellMemory();
}

void Engine_EnterLearn(int target, const char* label) {
  S.learn_mode = true;
  S.learn_target = target;
  S.learn_label = label;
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

void Engine_DoActionRelease(int id) {
  if (!S.active || id < 13 || id > 16) return;
  const auto tracks = AllTracks();
  const int idx = (int)std::floor(S.scroll_y) + (id - 12);
  if (idx >= 1 && idx <= (int)tracks.size()) Engine_CellRelease(TrackGuid(tracks[idx - 1]));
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
      Engine_CellPress(tr, TrackGuid(tr));  // honours the clip's launch mode
    }
    return;
  }
  if (id == 28) {
    Engine_StopAll();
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
  if (id >= 23 && id <= 27) {
    if (id == 23) UndoLastRecording();
    else if (id == 24) S.quant_index = (S.quant_index + 1) % QuantCount();
    else if (id == 25) S.fade_on_launch = !S.fade_on_launch;
    else if (id == 26) S.fade_on_stop = !S.fade_on_stop;
    else S.auto_warp = !S.auto_warp;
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
      if (Now() - S.delete_armed_at >= 1.5) {
        S.delete_armed_at = Now();  // first press only arms it
      } else if (count > 0) {
        S.delete_armed_at = -10.0;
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
  if (g_midi_recent) {  // ignore whatever is already in the MIDI history
    char buf[64];
    int sz = (int)sizeof(buf), ts = 0, dev = 0, loop = 0;
    double pp = 0.0;
    S.last_midi_seq = (unsigned)g_midi_recent(0, buf, &sz, &ts, &dev, &pp, &loop);
  }
}

void Engine_Close() {
  if (S.audition) CleanupAudition();  // audition clips never stay on the timeline
  S = State();
}

// ---- v5.7 additions ----------------------------------------------------------
void Engine_RequestRetime() { S.retime_at = Now() + 0.3; }  // wait for the tempo to settle

// Re-place playing loops on the next bar, where they would be had they been in time all along.
static void ProcessRetime() {
  if (S.retime_at <= 0 || Now() < S.retime_at) return;
  S.retime_at = 0;
  if (!IsPlaying()) return;
  const double target = NextGridTimeQ(SchedulePos(), 4);
  MediaTrack* selected = GetSelectedTrack(nullptr, 0);
  const std::string last = S.last_launched_guid;
  for (auto& kv : S.staged) {
    Staged& st = kv.second;
    MediaTrack* tr = FindTrackByGuid(kv.first);
    if (!tr || !st.last_end || !st.item_len || st.stopped || st.cs.oneshot || !st.anchor_qn) continue;
    const double now_qn = TimeMap2_timeToQN(nullptr, target);
    double loop_qn = TimeMap2_timeToQN(nullptr, *st.last_end) - TimeMap2_timeToQN(nullptr, *st.last_end - *st.item_len);
    loop_qn = std::max(4.0, std::floor(loop_qn / 4.0 + 0.5) * 4.0);  // whole 4/4 bars
    double into = std::fmod(now_qn - *st.anchor_qn, loop_qn);
    if (into < 0) into += loop_qn;
    double phase = target - TimeMap2_QNToTime(nullptr, now_qn - into);
    if (phase < 0.01 || !S.auto_warp) phase = 0;
    const double anchor = *st.anchor_qn;
    RelaunchAt(tr, kv.first, st, target, phase);
    st.anchor_qn = anchor;
  }
  if (selected) SetOnlyTrackSelected(selected);
  S.last_launched_guid = last;
}

static void CleanupAudition() {
  for (auto& kv : S.staged) {
    Staged& st = kv.second;
    if (st.audition_items.empty()) continue;
    if (MediaTrack* tr = FindTrackByGuid(kv.first))
      for (int i = CountTrackMediaItems(tr) - 1; i >= 0; --i) {
        MediaItem* item = GetTrackMediaItem(tr, i);
        if (std::find(st.audition_items.begin(), st.audition_items.end(), item) != st.audition_items.end())
          DeleteTrackMediaItem(tr, item);
      }
    st.audition_items.clear();
    st.last_end.reset();
    st.item_len.reset();
    st.native_end.reset();
    st.current_item = nullptr;
    st.fa_armed = false;
    st.stopped = true;
  }
  UpdateArrange();
}

void Engine_ToggleAudition() {
  S.audition = !S.audition;
  if (!S.audition) CleanupAudition();
  SaveSettings();
}

static void ForgetPlayback() {
  for (auto& kv : S.staged) {
    Staged& st = kv.second;
    st.last_end.reset();
    st.item_len.reset();
    st.native_end.reset();
    st.current_item = nullptr;
    st.audition_items.clear();
    st.fa_armed = false;
    st.stopped = true;
  }
}

void Engine_ClearAll() {
  if (S.is_recording_active) {
    Main_OnCommand(1016, 0);
    CancelActiveRecording();
  }
  Undo_BeginBlock();
  for (MediaTrack* tr : AllTracks())
    for (int i = CountTrackMediaItems(tr) - 1; i >= 0; --i) DeleteTrackMediaItem(tr, GetTrackMediaItem(tr, i));
  ForgetPlayback();
  UpdateArrange();
  Undo_EndBlock("CONSOLE LOOPER: CLEAR ALL MEDIA", -1);
}

void Engine_Undo() {
  const char* name = Undo_CanUndo2 ? Undo_CanUndo2(nullptr) : nullptr;
  if (!name || !*name) { S.undo_note = "Nothing to undo"; return; }
  S.undo_note = std::string("Undid: ") + name;
  Main_OnCommand(40029, 0);
  for (auto& kv : S.staged) {
    Staged& st = kv.second;
    if (st.current_item && !ValidatePtr2(nullptr, st.current_item, "MediaItem*")) {
      st.last_end.reset();
      st.item_len.reset();
      st.native_end.reset();
      st.current_item = nullptr;
      st.stopped = true;
    }
  }
}

static void FadeItem(MediaItem* item) {
  if (!item || !ValidatePtr2(nullptr, item, "MediaItem*")) return;
  ApplyFadeIn(item);
  ApplyFadeOut(item, GetMediaItemInfo_Value(item, "D_LENGTH"));
  UpdateItemInProject(item);
}
void Engine_ApplyFades() {
  for (auto& kv : S.staged) FadeItem(kv.second.current_item);
  SaveSettings();
}

void Engine_ApplyClip(const std::string& guid) {  // pitch changes are heard at once
  auto it = S.staged.find(guid);
  if (it == S.staged.end() || !it->second.current_item) return;
  if (!ValidatePtr2(nullptr, it->second.current_item, "MediaItem*")) return;
  if (MediaItem_Take* take = GetActiveTake(it->second.current_item))
    SetMediaItemTakeInfo_Value(take, "D_PITCH", (double)it->second.cs.transpose);
  UpdateArrange();
}

void Engine_ForgetBinding() {
  for (int i = 0; i < 0x10000; ++i) {  // drop stale keys so removed mappings stay removed
    const bool used = S.note_map.count(i) != 0;
    if (!used && ((i >> 8) == 0x90 || (i >> 8) == 0xB0) && (i & 255) < 128) {
      char key[32];
      snprintf(key, sizeof(key), "NOTE_%d", i);
      SetProjExtState(nullptr, kExt, key, "");
    }
  }
  for (int v = 1; v < 128; ++v)
    if (!S.midi_map.count(v)) {
      char key[32];
      snprintf(key, sizeof(key), "MIDI_%d", v);
      SetProjExtState(nullptr, kExt, key, "");
    }
  SaveCellMemory();
}

void Engine_ReleaseHeld() {
  if (!S.held_guid.empty()) Engine_CellRelease(S.held_guid);
}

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
    Engine_CancelLearn("MIDI learn timed out - no MIDI note or CC arrived. Is the MIDI input enabled (Preferences > MIDI Devices) or the virtual keyboard open?\n");

  ProcessMidiInput();
  if (Master_GetTempo) {
    const double bpm = Master_GetTempo();
    if (S.last_bpm > 0 && std::fabs(bpm - S.last_bpm) >= 0.01 && S.auto_warp) Engine_RequestRetime();
    S.last_bpm = bpm;
  }
  ProcessRetime();
  if (S.audition && !IsPlaying()) CleanupAudition();
  HandleTransportStop();
  ValidateStagedItems();
  RunLoopEngine();
  CheckRecordingComplete();
  CheckPendingTransportStop();
  ProcessFollowActions();
  ProcessRepeat();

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
