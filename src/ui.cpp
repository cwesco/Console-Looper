// Console Looper - window. Mirrors Draw_Interface() and its pages in Console_Looper.lua v5.7.
#ifndef WDL_NO_DEFINE_MINMAX
#define WDL_NO_DEFINE_MINMAX
#endif
#ifdef _WIN32
#include <windows.h>
#else
#include "WDL/swell/swell.h"
#include "WDL/swell/swell-dlggen.h"
#endif

#include "cl.h"
#include "resource.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <map>
#include <string>
#include <vector>

extern HINSTANCE g_hInst;

namespace cl {
void UI_Recreate(bool docked);
namespace {

HWND g_hwnd = nullptr;
bool g_docked = false, g_recreating = false;
double g_ox = 0;
HFONT g_f10 = nullptr, g_f11 = nullptr, g_f11b = nullptr, g_f13b = nullptr, g_f14 = nullptr;
const char* kDockIdent = "ConsoleLooperWindow";
const char* kWinExt = "ConsoleLooperExt";

enum Page { MAIN, MIXER, GLOBAL, CLIP };
Page g_page = MAIN;
bool g_restore_xfade = false;  // REAPER auto-crossfade was on before the looper opened
bool g_menu = false, g_learn = false;
double g_clear_armed = -10.0;
std::string g_copy_guid;

struct Col { double r, g, b; };
// ---- themes (v5.7) ------------------------------------------------------------
const char* const kThemeNames[] = {"Default", "REAPER", "Able", "Bit", "Adaptive"};
int g_theme = -1;
bool g_raw = false;  // draw without theming (corner marks stay white)
struct Palette { Col bg, grid, button, border, dim, text, accent; };
Col Hex(int v) { return {((v >> 16) & 255) / 255.0, ((v >> 8) & 255) / 255.0, (v & 255) / 255.0}; }
Col MixCol(const Col& a, const Col& b, double t) { return {a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t}; }
double Luma(const Col& c) { return 0.299 * c.r + 0.587 * c.g + 0.114 * c.b; }

Col NativeCol(const char* key, int fallback) {
  const int n = GetThemeColor ? GetThemeColor(key, 0) : -1;
  if (n < 0) return Hex(fallback);
  int r = 0, g = 0, b = 0;
  ColorFromNative(n, &r, &g, &b);
  return {r / 255.0, g / 255.0, b / 255.0};
}

Palette ThemePalette() {
  if (g_theme == 1) return {Hex(0x333333), Hex(0x404040), Hex(0x4F4F4F), Hex(0x6B6B6B), Hex(0xB8B8B8), Hex(0xE6E6E6), Hex(0x1ABD99)};
  if (g_theme == 2) return {Hex(0xA5A5A5), Hex(0x999999), Hex(0xBCBCBC), Hex(0x292929), Hex(0x2A2A2A), Hex(0x111111), Hex(0xFFB52B)};
  if (g_theme == 3) return {Hex(0x2B2B2B), Hex(0x393939), Hex(0x545454), Hex(0x6B6B6B), Hex(0xB4B4B4), Hex(0xDCDCDC), Hex(0xE0781C)};
  const Col bg = NativeCol("col_main_bg2", 0x333333);
  Col text = NativeCol("col_main_text2", 0xE6E6E6);
  if (std::fabs(Luma(bg) - Luma(text)) < 0.4) text = Hex(Luma(bg) > 0.5 ? 0x111111 : 0xEBEBEB);
  return {bg, MixCol(bg, text, 0.07), MixCol(bg, text, 0.15), MixCol(bg, text, 0.30), MixCol(bg, text, 0.80), text,
          NativeCol("col_toolbar_text_on", 0x1ABD99)};
}

void LoadTheme() {
  if (g_theme >= 0) return;
  g_theme = 0;
  const char* v = GetExtState ? GetExtState("ConsoleLooperTheme", "name") : "";
  for (int i = 0; v && i < 5; ++i)
    if (!strcmp(v, kThemeNames[i])) g_theme = i;
}

Col Themed(const Col& c) {
  if (g_theme <= 0) return c;
  const Palette p = ThemePalette();
  const double spread = std::max({c.r, c.g, c.b}) - std::min({c.r, c.g, c.b}), l = Luma(c);
  if (c.b > c.r + 0.08 && c.b >= c.g - 0.02 && spread < 0.38) {  // slate blue -> accent
    const double k = std::max(0.6, std::min(1.15, l / 0.5));
    return {std::min(1.0, p.accent.r * k), std::min(1.0, p.accent.g * k), std::min(1.0, p.accent.b * k)};
  }
  if (spread >= 0.12) return c;  // status and track colours are kept
  const double at[] = {0.0, 0.10, 0.14, 0.21, 0.32, 0.70, 0.92, 1.01};
  const Col to[] = {p.bg, p.bg, p.grid, p.button, p.border, p.dim, p.text, p.text};
  for (int i = 1; i < 8; ++i)
    if (l <= at[i]) return MixCol(to[i - 1], to[i], (l - at[i - 1]) / (at[i] - at[i - 1]));
  return p.text;
}

std::string Upper(const char* s) {
  std::string u(s);
  for (char& ch : u)
    if (ch >= 'a' && ch <= 'z') ch = (char)(ch - 32);
  return u;
}

COLORREF CR(const Col& in) {
  const Col c = g_raw ? in : Themed(in);
  auto q = [](double v) { return (int)(std::max(0.0, std::min(1.0, v)) * 255.0 + 0.5); };
  return RGB(q(c.r), q(c.g), q(c.b));
}


// ---- drawing ---------------------------------------------------------------
Col Over(const Col& fg, double a, const Col& bg) { return MixCol(bg, fg, a); }
void Fill(HDC dc, double x, double y, double w, double h, const Col& c) {
  if (std::lround(w) <= 0 || std::lround(h) <= 0) return;
  HBRUSH b = CreateSolidBrush(CR(c));
  RECT r = {(int)std::lround(x + g_ox), (int)std::lround(y), (int)std::lround(x + g_ox + w), (int)std::lround(y + h)};
  FillRect(dc, &r, b);
  DeleteObject(b);
}
void Frame(HDC dc, double x, double y, double w, double h, const Col& c) {
  Fill(dc, x, y, w, 1, c); Fill(dc, x, y + h - 1, w, 1, c);
  Fill(dc, x, y, 1, h, c); Fill(dc, x + w - 1, y, 1, h, c);
}
void Text(HDC dc, HFONT f, double x, double y, double w, double h, const std::string& s, const Col& c, bool centre = false) {
  SelectObject(dc, f);
  SetBkMode(dc, TRANSPARENT);
  SetTextColor(dc, CR(c));
  RECT r = {(int)(x + g_ox), (int)y, (int)(x + g_ox + w), (int)(y + h)};
  DrawText(dc, Upper(s.c_str()).c_str(), -1, &r, (centre ? DT_CENTER | DT_VCENTER : DT_LEFT | DT_TOP) | DT_NOPREFIX | DT_SINGLELINE);
}
std::string Fmt(const char* f, double v) { char b[64]; snprintf(b, sizeof(b), f, v); return b; }

// ---- hit list: rebuilt by every paint, searched newest first ---------------
struct Hit {
  double x, y, w, h;
  std::function<void(int, int, bool)> left;  // x, y, cmd/ctrl held
  std::function<void()> right;
};
std::vector<Hit> g_hits;
std::function<void(int, int)> g_drag;  // active knob / slider / fader / scrollbar

void AddHit(double x, double y, double w, double h, std::function<void(int, int, bool)> l, std::function<void()> r = nullptr) {
  g_hits.push_back({x, y, w, h, std::move(l), std::move(r)});
}

const Col kBg{0.10, 0.10, 0.11}, kGrid{0.14, 0.14, 0.15}, kTxt{0.70, 0.70, 0.72}, kAccent{0.35, 0.45, 0.55},
    kEmpty{0.18, 0.18, 0.19}, kWhite{0.92, 0.92, 0.94}, kBtn{0.20, 0.21, 0.23}, kRed{1.0, 0.35, 0.3};

void Button(HDC dc, double x, double y, double w, double h, const std::string& label, bool active,
            std::function<void()> click, std::function<void()> right = nullptr, const Col* col = nullptr, HFONT font = nullptr) {
  const Col bg = active ? (col ? *col : Col{0.30, 0.36, 0.43}) : kBtn;
  Fill(dc, x, y, w, h, bg);
  Frame(dc, x, y, w, h, col ? kWhite : Col{0.30, 0.31, 0.34});
  Text(dc, font ? font : g_f11b, x, y, w, h, label, kWhite, true);
  AddHit(x, y, w, h, [click](int, int, bool) { click(); }, std::move(right));
}

// Knob: drag up/down, double-click resets.
void Knob(HDC dc, int id, double cx, double top, double r, double val, double lo, double hi, double def,
          const char* label, const char* fmt, std::function<void(double)> set) {
  const double cy = top + r, frac = std::max(0.0, std::min(1.0, (val - lo) / (hi - lo)));
  HBRUSH b = CreateSolidBrush(CR(kBtn));
  HPEN p = CreatePen(PS_SOLID, 1, CR(kBtn));
  HGDIOBJ ob = SelectObject(dc, b), op = SelectObject(dc, p);
  Ellipse(dc, (int)(cx + g_ox - r + 5), (int)(cy - r + 5), (int)(cx + g_ox + r - 5), (int)(cy + r - 5));
  SelectObject(dc, ob); SelectObject(dc, op);
  DeleteObject(b); DeleteObject(p);
  auto stroke = [&](const Col& c, double r0, double r1, double a0, double a1) {
    HPEN pen = CreatePen(PS_SOLID, 2, CR(c));
    HGDIOBJ old = SelectObject(dc, pen);
    MoveToEx(dc, (int)std::lround(cx + g_ox + std::sin(a0) * r0), (int)std::lround(cy - std::cos(a0) * r0), nullptr);
    LineTo(dc, (int)std::lround(cx + g_ox + std::sin(a1) * r1), (int)std::lround(cy - std::cos(a1) * r1));
    SelectObject(dc, old);
    DeleteObject(pen);
  };
  const double end = -2.356 + frac * 4.712;
  for (int i = 0; i < 20; ++i)
    stroke({0.55, 0.72, 0.90}, r - 2, r - 2, -2.356 + (end + 2.356) * i / 20, -2.356 + (end + 2.356) * (i + 1) / 20);
  stroke(kWhite, r * 0.25, r - 6, end, end);
  Text(dc, g_f10, cx - r - 12, top - 16, r * 2 + 24, 14, label, {0.65, 0.67, 0.72}, true);
  Text(dc, g_f10, cx - r - 12, top + r * 2 + 2, r * 2 + 24, 14, Fmt(fmt, val), kWhite, true);
  AddHit(cx - r, top, r * 2, r * 2, [=](int, int y, bool) {
    static int last_id = -1;
    static double last_time = 0;
    const bool dbl = last_id == id && Now() - last_time < 0.3;
    last_id = id;
    last_time = Now();
    if (dbl) { set(def); return; }
    const int y0 = y;
    g_drag = [=](int, int my) { set(std::max(lo, std::min(hi, val + (y0 - my) * (hi - lo) / 150.0))); };
  });
}

std::vector<MediaTrack*> Tracks() {
  std::vector<MediaTrack*> v;
  for (int i = 0; i < CountTracks(nullptr); ++i) v.push_back(GetTrack(nullptr, i));
  return v;
}
int TrackNumber(MediaTrack* tr) {
  const auto t = Tracks();
  for (size_t i = 0; i < t.size(); ++i)
    if (t[i] == tr) return (int)i + 1;
  return 0;
}
// min/max pairs per file, built once
const std::vector<std::pair<float, float>>& Peaks(const std::string& path) {
  static std::map<std::string, std::vector<std::pair<float, float>>> cache;
  auto found = cache.find(path);
  if (found != cache.end()) return found->second;
  auto& out = cache[path];
  if (!PCM_Source_CreateFromFile || !PCM_Source_GetPeaks) return out;
  PCM_source* src = PCM_Source_CreateFromFile(path.c_str());
  if (!src) return out;
  bool qn = false;
  const double len = GetMediaSourceLength(src, &qn);
  const int ch = std::max(1, GetMediaSourceNumChannels(src)), n = 96;
  if (len > 0 && !qn) {
    if (PCM_Source_BuildPeaks(src, 0)) {
      while (PCM_Source_BuildPeaks(src, 1)) {}
      PCM_Source_BuildPeaks(src, 2);
    }
    std::vector<double> buf((size_t)n * ch * 2, 0.0);
    if ((PCM_Source_GetPeaks(src, n / len, 0.0, ch, n, 0, buf.data()) & 0xFFFFF) > 0)
      for (int i = 0; i < n; ++i) {
        double mx = 0, mn = 0;
        for (int c = 0; c < ch; ++c) {
          mx = std::max(mx, buf[(size_t)i * ch + c]);
          mn = std::min(mn, buf[(size_t)(n + i) * ch + c]);
        }
        out.push_back({(float)std::max(-1.0, mn), (float)std::min(1.0, mx)});
      }
  }
  PCM_Source_Destroy(src);
  return out;
}


const int M = 11, TOP = 34, RECT_H = 52, LIST_W = 310, FULL_W = 328, PANEL_H = 4 * 52 + 15;

// ---- main page -------------------------------------------------------------
void DrawMain(HDC dc) {
  const auto tracks = Tracks();
  const int base = (int)std::floor(S.scroll_y);
  const bool playing = (GetPlayState() & 1) != 0;
  const double pos = GetPlayPosition(), pulse = (std::sin(Now() * 8) + 1) / 2;
  const double stop_x = M + LIST_W - 30, cell_w = stop_x - M - 16 - 2, load_x = M + cell_w + 2;
  MediaTrack* sel = GetSelectedTrack(nullptr, 0);

  for (int i = 0; i < kViewLimit && base + i < (int)tracks.size(); ++i) {
    MediaTrack* tr = tracks[base + i];
    const std::string guid = TrackGuid(tr);
    const double y = TOP + i * (RECT_H + 5);
    auto it = S.staged.find(guid);
    const Staged* st = it == S.staged.end() ? nullptr : &it->second;
    const bool live = st && st->last_end && playing && !st->stopped;

    Col cell = kEmpty;
    const int native = GetTrackColor(tr);
    if (native) {
      int r = 0, g = 0, b = 0;
      ColorFromNative(native, &r, &g, &b);
      cell = Over({r / 255.0, g / 255.0, b / 255.0}, live ? 0.55 + pulse * 0.3 : 0.55, kBg);
    } else if (live) {
      cell = Over(kAccent, 0.35 + pulse * 0.25, kBg);
    }
    Fill(dc, M, y, cell_w, RECT_H, cell);

    const bool missing = st && CellMissing(*st);
    if (st && !missing && !st->path.empty()) {
      const auto& pk = Peaks(st->path);
      for (size_t k = 0; k < pk.size(); ++k) {
        const double wx = M + 2 + k * (cell_w - 4) / pk.size(), top = y + 24.5 - pk[k].second * 9.5;
        Fill(dc, wx, top, 2, std::max(1.0, y + 24.5 - pk[k].first * 9.5 - top), Over({0.68, 0.74, 0.84}, 0.6, cell));
      }
    }
    if (live && st->item_len && *st->item_len > 0) {
      double frac = std::fmod((pos - (*st->last_end - *st->item_len)) / *st->item_len, 1.0);
      if (frac < 0) frac += 1.0;
      Fill(dc, M, y + RECT_H - 3, cell_w, 3, {0.05, 0.05, 0.06});
      Fill(dc, M, y + RECT_H - 3, std::floor(cell_w * frac), 3, {0.95, 0.82, 0.2});
    }
    if (sel == tr) Frame(dc, M, y, cell_w, RECT_H, {1, 0, 0});

    const std::string num = "Track " + std::to_string(base + i + 1);
    Text(dc, g_f11, M + 8, y + 2, 60, 14, num, kWhite);
    char name[256] = "";
    GetSetMediaTrackInfo_String(tr, "P_NAME", name, false);
    if (name[0] && Upper(name) != Upper(num.c_str()))
      Text(dc, g_f11, M + 68, y + 2, cell_w - 90, 14, "[" + std::string(name) + "]", kWhite);

    Fill(dc, M + 6, y + 35, cell_w - 12, 13, Over({0, 0, 0}, 0.52, cell));
    std::string badge = st ? st->name : "[Empty]";
    if (missing) badge = "MISSING: " + badge;
    Text(dc, g_f10, M + 10, y + 36, cell_w - 20, 12, badge, missing ? kRed : (st ? kWhite : Col{0.5, 0.5, 0.52}));

    if (st) {  // one-shot "1" or loop infinity, white in every theme
      g_raw = true;
      Text(dc, g_f11, M + cell_w - 18, y + 1, 16, 14, st->cs.oneshot ? "1" : "\xE2\x88\x9E", {1, 1, 1});
      g_raw = false;
    }

    AddHit(M, y, cell_w, RECT_H, [tr, guid](int, int, bool mod) {
      if (mod && S.staged.count(guid)) { g_copy_guid = guid; return; }
      SetOnlyTrackSelected(tr);
      Engine_CellPress(tr, guid);
    });
    Fill(dc, load_x, y, 16, RECT_H, kGrid);
    Text(dc, g_f14, load_x, y, 16, RECT_H, "+", kWhite, true);
    AddHit(load_x, y, 16, RECT_H, [guid](int, int, bool) { LoadClipDialog(guid); });
    const Col stop{live ? 0.6 : 0.2, 0.1, 0.1};
    Fill(dc, stop_x, y, 30, RECT_H, stop);
    Text(dc, g_f14, stop_x, y, 30, RECT_H, "X", kWhite, true);
    AddHit(stop_x, y, 30, RECT_H, [tr, guid](int, int, bool) { StopCell(tr, guid); });
  }

  const double sb_x = kWindowW - M - 12;
  Fill(dc, sb_x, TOP, 12, PANEL_H, kGrid);
  const int n = (int)tracks.size();
  if (n > kViewLimit) {
    const int max_scroll = n - kViewLimit;
    const double grab = std::max(10.0, (double)kViewLimit / n * PANEL_H), travel = PANEL_H - grab;
    const double at = TOP + S.scroll_y / max_scroll * travel;
    Fill(dc, sb_x + 2, at, 8, grab, {0.4, 0.4, 0.4});
    AddHit(sb_x, TOP, 12, PANEL_H, [=](int, int y, bool) {
      const double offset = (y >= at && y <= at + grab) ? y - at : grab / 2;
      g_drag = [=](int, int my) {
        const double f = std::max(0.0, std::min(1.0, (my - offset - TOP) / travel));
        S.scroll_y = std::floor(f * max_scroll + 0.5);
      };
      g_drag(0, y);
    });
  }
}

void DrawGrid(HDC dc) {
  static const char* names[12] = {"+", "Grab", "Launch 4", "Up", "-", "Clear Sel", "Rec", "Down", "< Start", "Stop", "Play", "End >"};
  const double bw = (kWindowW - M * 2 - 15) / 4.0;
  for (int i = 0; i < 12; ++i) {
    const double x = M + (i % 4) * (bw + 5), y = 262 + (i / 4) * 33, w = i == 6 ? std::floor(bw * 0.58) : bw;
    const bool rec = i == 6 && S.is_recording_active;
    const bool sure = i == 4 && Now() - S.delete_armed_at < 1.5;
    const bool flash = S.flash_id == i + 1 && Now() - S.flash_time < 0.1;
    Fill(dc, x, y, w, 28, rec ? Col{0.8, 0.2, 0.2} : (flash ? kAccent : kGrid));
    Text(dc, g_f11b, x, y, w, 28, sure ? "Sure?" : (rec ? "Stop" : names[i]), sure ? kRed : kTxt, true);
    AddHit(x, y, w, 28, [i](int, int, bool) { Engine_DoAction(i + 1); });
    if (i == 6) {
      const double sx = x + w + 3, sw = bw - w - 3;
      Fill(dc, sx, y, sw, 28, kEmpty);
      Fill(dc, sx, y, std::floor((S.record_bar_length - 1) / 15.0 * sw), 28, Over(kAccent, 0.6, kEmpty));
      Text(dc, g_f10, sx, y, sw, 28, std::to_string(S.record_bar_length) + "b", kWhite, true);
      AddHit(sx, y, sw, 28, [sx, sw](int mx, int my, bool) {
        g_drag = [sx, sw](int px, int) {
          const double f = std::max(0.0, std::min(1.0, (px - sx) / sw));
          S.record_bar_length = std::max(1, std::min(16, (int)std::floor(f * 15.99) + 1));
          SettingsChanged();
        };
        g_drag(mx, my);
      });
    }
  }
}

// ---- mixer -------------------------------------------------------------------
void DrawMixer(HDC dc) {
  const auto tracks = Tracks();
  const int base = (int)std::floor(S.scroll_y);
  for (int t = 0; t < kViewLimit; ++t) {
    const double y = TOP + t * (RECT_H + 5);
    Fill(dc, M, y, FULL_W, RECT_H, {0.16, 0.16, 0.17});
    Frame(dc, M, y, FULL_W, RECT_H, {0.28, 0.29, 0.32});
    if (base + t >= (int)tracks.size()) continue;
    MediaTrack* tr = tracks[base + t];
    if (GetSelectedTrack(nullptr, 0) == tr) Frame(dc, M, y, FULL_W, RECT_H, {1, 0, 0});
    AddHit(M, y, 56, RECT_H, [tr](int, int, bool) { SetOnlyTrackSelected(tr); });
    Text(dc, g_f11b, M + 8, y + 6, 50, 14, "Trk " + std::to_string(base + t + 1), kWhite);
    const bool muted = GetMediaTrackInfo_Value(tr, "B_MUTE") == 1;
    Button(dc, M + 8, y + 22, 44, 16, "Mute", muted, [tr, muted] { SetMediaTrackInfo_Value(tr, "B_MUTE", muted ? 0 : 1); });
    const double mx = M + 60, mw = FULL_W - 56 - 52 - 14;
    for (int c = 0; c < 2; ++c) {
      const double peak = Track_GetPeakInfo ? Track_GetPeakInfo(tr, c) : 0.0;
      const double db = peak > 0 ? 20 * std::log10(peak) : -60.0, f = std::max(0.0, std::min(1.0, (db + 60) / 66));
      Fill(dc, mx, y + 5 + c * 9, mw, 7, kEmpty);
      Fill(dc, mx, y + 5 + c * 9, mw * f, 7, db > 0 ? Col{0.85, 0.2, 0.2} : Col{0.2, 0.75, 0.35});
    }
    const double vol = GetMediaTrackInfo_Value(tr, "D_VOL");
    const double db = vol > 0 ? std::max(-60.0, 20 * std::log10(vol)) : -60.0;
    Fill(dc, mx, y + 31, mw, 4, kGrid);
    Fill(dc, mx + (db + 60) / 66 * (mw - 8), y + 26, 8, 14, kWhite);
    Text(dc, g_f10, M + FULL_W - 56, y, 52, RECT_H, db <= -59.9 ? "-inf" : Fmt("%+.1f dB", db), kWhite, true);
    AddHit(mx, y + 25, mw, 20, [=](int x, int py, bool) {
      g_drag = [=](int px, int) {
        const double v = -60 + 66 * std::max(0.0, std::min(1.0, (px - mx) / mw));
        SetMediaTrackInfo_Value(tr, "D_VOL", v <= -60 ? 0.0 : std::pow(10.0, v / 20));
      };
      g_drag(x, py);
    });
  }
}

// ---- global --------------------------------------------------------------------
void Panel(HDC dc, const Col& frame) {
  Fill(dc, M, TOP, FULL_W, 324, {0.15, 0.155, 0.165});
  Frame(dc, M, TOP, FULL_W, 324, frame);
}
void DrawGlobal(HDC dc) {
  Panel(dc, {0.30, 0.31, 0.34});
  Text(dc, g_f13b, M + 12, TOP + 10, 300, 16, "Global Options", kWhite);
  const double bw = (FULL_W - 36) / 2;
  Button(dc, M + 12, TOP + 38, bw, 28, "Undo Last", false, [] { Engine_Undo(); });
  Button(dc, M + 24 + bw, TOP + 38, bw, 28, "Stop All", false, [] { Engine_DoAction(10); });
  static const char* q[] = {"Quantize: Off", "Quantize: Start", "Quantize: Stop", "Quantize: Start + Stop"};
  Button(dc, M + 12, TOP + 76, FULL_W - 24, 28, q[S.quant_mode & 3], S.quant_mode != 0, [] {
    S.quant_mode = (S.quant_mode + 1) % 4;
    SettingsChanged();
  });
  Knob(dc, 201, M + 69, TOP + 146, 24, S.fade_in_ms, 0, 500, 0, "Fade In", "%.0f ms",
       [](double v) { S.fade_in_ms = (int)std::lround(v); Engine_ApplyFades(); });
  Knob(dc, 202, M + 179, TOP + 146, 24, S.fade_out_ms, 0, 500, 0, "Fade Out", "%.0f ms",
       [](double v) { S.fade_out_ms = (int)std::lround(v); Engine_ApplyFades(); });
  Text(dc, g_f10, M + 12, TOP + 284, 300, 14, S.undo_note, {0.55, 0.57, 0.62});
  Text(dc, g_f10, M + 12, TOP + 302, 300, 14,
       Fmt("BPM: %.2f", Master_GetTempo ? Master_GetTempo() : 120.0) + " | Warp: " + (S.auto_warp ? "ON" : "OFF"), {0.55, 0.57, 0.62});
}

// ---- clip ----------------------------------------------------------------------
void DrawClip(HDC dc) {
  Panel(dc, {0.30, 0.31, 0.34});
  MediaTrack* tr = GetSelectedTrack(nullptr, 0);
  if (!tr) { Text(dc, g_f13b, M + 12, TOP + 10, 300, 16, "Clip - Select a track", kWhite); return; }
  const std::string guid = TrackGuid(tr);
  auto it = S.staged.find(guid);
  Text(dc, g_f13b, M + 12, TOP + 7, 300, 16, "Track " + std::to_string(TrackNumber(tr)), kWhite);
  const bool has = it != S.staged.end();
  Text(dc, g_f11, M + 12, TOP + 24, 300, 14, has ? it->second.name : "[Empty]", {0.68, 0.72, 0.78});
  if (!has) return;
  const ClipSettings c = it->second.cs;
  auto edit = [guid](const std::function<void(ClipSettings&)>& f) {
    auto s = S.staged.find(guid);
    if (s == S.staged.end()) return;
    f(s->second.cs);
    Engine_ApplyClip(guid);
    SaveCellMemory();
  };
  const double bw = (FULL_W - 36) / 2;
  Button(dc, M + 12, TOP + 46, bw, 26, c.oneshot ? "One-shot: ON" : "One-shot: OFF", c.oneshot,
         [edit] { edit([](ClipSettings& s) { s.oneshot = !s.oneshot; }); });
  Button(dc, M + 24 + bw, TOP + 46, bw, 26, c.quant < 0 ? "Quantize: Global" : (c.quant == 0 ? "Quantize: OFF" : "Quantize: ON"), c.quant >= 0,
         [edit] { edit([](ClipSettings& s) { s.quant = s.quant < 0 ? 0 : (s.quant == 0 ? 4 : -1); }); });
  // the script's action list, mapped onto the engine's values
  static const int kFa[7] = {FA_NONE, FA_STOP, FA_NEXT, FA_PREV, FA_FIRST, FA_LAST, FA_OTHER};
  static const char* kFaName[7] = {"None", "Stop", "Next", "Prev", "First", "Last", "Random"};
  auto index = [](int v) { for (int i = 0; i < 7; ++i) if (kFa[i] == v) return i; return 0; };
  const int a = index(c.fa_a), b = index(c.fa_b);
  Button(dc, M + 12, TOP + 88, bw, 26, std::string("A: ") + kFaName[a], a > 0,
         [edit, a] { edit([a](ClipSettings& s) { s.fa_a = kFa[(a + 1) % 7]; }); });
  Button(dc, M + 24 + bw, TOP + 88, bw, 26, std::string("B: ") + kFaName[b], b > 0,
         [edit, b] { edit([b](ClipSettings& s) { s.fa_b = kFa[(b + 1) % 7]; }); });
  Button(dc, M + 12, TOP + 222, FULL_W - 24, 26, c.legato ? "Relaunch: Legato" : "Relaunch: From start", c.legato,
         [edit] { edit([](ClipSettings& s) { s.legato = !s.legato; }); });
  Knob(dc, 301, M + 44, TOP + 152, 22, 100 - c.fa_chance, 0, 100, 0, "Chance", "%.0f%%",
       [edit](double v) { edit([v](ClipSettings& s) { s.fa_chance = 100 - (int)std::lround(v); }); });
  Knob(dc, 302, M + 120, TOP + 152, 22, c.fa_bars, 0, 16, 0, "Follow", "%.0f",
       [edit](double v) { edit([v](ClipSettings& s) { s.fa_bars = (int)std::lround(v); }); });
  const double vol = GetMediaTrackInfo_Value(tr, "D_VOL"), db = vol > 0 ? std::max(-60.0, 20 * std::log10(vol)) : -60.0;
  Knob(dc, 303, M + 196, TOP + 152, 22, db, -60, 6, 0, "Gain", "%+.0f",
       [tr](double v) { SetMediaTrackInfo_Value(tr, "D_VOL", v <= -60 ? 0.0 : std::pow(10.0, v / 20)); });
  Knob(dc, 304, M + 272, TOP + 152, 22, c.transpose, -12, 12, 0, "Pitch", "%+.0f st",
       [edit](double v) { edit([v](ClipSettings& s) { s.transpose = (int)std::lround(v); }); });
}

// ---- MIDI learn ------------------------------------------------------------------
std::string Binding(int id) {
  for (const auto& kv : S.note_map)
    if (kv.second == id) { char b[24]; snprintf(b, sizeof(b), "%02X:%d", kv.first >> 8, kv.first & 255); return b; }
  for (const auto& kv : S.midi_map)
    if (kv.second == id) return "V:" + std::to_string(kv.first);
  return "OFF";
}
void DrawLearn(HDC dc) {
  Panel(dc, {1.0, 0.82, 0.0});
  Text(dc, g_f11b, M + 10, TOP + 8, 240, 14, "Click A Button/Wiggle Knob", {1.0, 0.85, 0.2});
  Button(dc, M + FULL_W - 60, TOP + 5, 52, 20, "Close", true, [] { g_learn = false; Engine_CancelLearn(nullptr); });
  struct Group { const char* title; std::vector<std::pair<int, int>> rows; };
  static const Group groups[] = {
      {"Cells: Launch / X (Stop)", {{13, 17}, {14, 18}, {15, 19}, {16, 20}}},
      {"Looping", {{7, 3}, {2, 6}}},
      {"Transport", {{11, 10}, {9, 12}}},
      {"Navigate", {{4, 8}, {21, 22}, {23, 0}}},
      {"Tracks", {{1, 5}}}};
  static const std::map<int, const char*> names = {
      {1, "+"}, {2, "Grab"}, {3, "Launch 4"}, {4, "Up"}, {5, "-"}, {6, "Clear Sel"}, {7, "Rec"}, {8, "Down"}, {9, "< Start"},
      {10, "Stop"}, {11, "Play"}, {12, "End >"}, {13, "Cell 1"}, {14, "Cell 2"}, {15, "Cell 3"}, {16, "Cell 4"},
      {17, "Cell 1 X"}, {18, "Cell 2 X"}, {19, "Cell 3 X"}, {20, "Cell 4 X"}, {21, "Scroll Up"}, {22, "Scroll Down"}, {23, "Scrollbar"}};
  const double bw = (FULL_W - 21) / 2;
  double y = TOP + 29;
  for (const Group& g : groups) {
    Text(dc, g_f10, M + 10, y + 1, 250, 12, g.title, {1.0, 0.85, 0.2});
    y += 12;
    for (const auto& row : g.rows) {
      const int ids[2] = {row.first, row.second};
      for (int col = 0; col < 2; ++col) {
        const int id = ids[col];
        if (!id) continue;
        const char* nm = names.at(id);
        const bool armed = S.learn_mode && S.learn_target == id;
        static const Col gold{0.95, 0.78, 0.05};
        Button(dc, M + 8 + col * (bw + 5), y, bw, 17, std::string(nm) + " [" + Binding(id) + "]", armed,
               [id, nm, armed] { if (armed) Engine_CancelLearn(nullptr); else Engine_EnterLearn(id, nm); },
               [id] {
                 for (auto i = S.note_map.begin(); i != S.note_map.end();) i = i->second == id ? S.note_map.erase(i) : std::next(i);
                 for (auto i = S.midi_map.begin(); i != S.midi_map.end();) i = i->second == id ? S.midi_map.erase(i) : std::next(i);
                 Engine_ForgetBinding();
               },
               armed ? &gold : nullptr, g_f10);
      }
      y += 19;
    }
  }
}

// ---- menu bar, menu, bottom row ---------------------------------------------------
void DrawMenu(HDC dc) {
  Fill(dc, M, 30, 185, 198, {0.11, 0.115, 0.125});
  Frame(dc, M, 30, 185, 198, {0.38, 0.42, 0.48});
  AddHit(0, 0, kWindowW, kWindowH, [](int, int, bool) { g_menu = false; });  // click outside closes
  const bool sure = Now() - g_clear_armed < 1.5;
  const std::string rows[8] = {
      std::string("Switch Mode (") + (S.audition ? "AUDITION" : "PRINT") + ")",
      sure ? "Click again to confirm" : "Clear All Media",
      g_learn ? "MIDI Learn (Close)" : "MIDI Learn",
      std::string("MIDI Map: ") + (S.midi_keys_on ? "ON" : "OFF"),
      std::string("Warp: ") + (S.auto_warp ? "ON" : "OFF"),
      std::string("Dock: ") + (g_docked ? "ON" : "OFF"),
      std::string("Theme: ") + kThemeNames[std::max(0, g_theme)],
      "Close"};
  for (int i = 0; i < 8; ++i) {
    const double y = 34 + i * 24;
    const Col c = (i == 7 || (i == 1 && sure)) ? kRed : (i == 2 ? Col{1.0, 0.92, 0.2} : (i == 4 ? Col{0.45, 0.82, 0.95} : kWhite));
    Text(dc, g_f11, M + 8, y + 4, 170, 16, rows[i], c);
    AddHit(M, y, 185, 24, [i](int, int, bool) {
      bool keep = false;
      if (i == 0) Engine_ToggleAudition();
      else if (i == 1) {
        if (Now() - g_clear_armed < 1.5) { g_clear_armed = -10; Engine_ClearAll(); }
        else { g_clear_armed = Now(); keep = true; }
      } else if (i == 2) {
        g_learn = !g_learn;
        if (!g_learn) Engine_CancelLearn(nullptr);
      } else if (i == 3) { S.midi_keys_on = !S.midi_keys_on; SettingsChanged(); }
      else if (i == 4) { S.auto_warp = !S.auto_warp; SettingsChanged(); Engine_RequestRetime(); }
      else if (i == 5) PostMessage(g_hwnd, WM_USER + 1001, g_docked ? 0 : 1, 0);
      else if (i == 6) {
        g_theme = (g_theme + 1) % 5;
        SetExtState("ConsoleLooperTheme", "name", kThemeNames[g_theme], true);
        keep = true;
      } else PostMessage(g_hwnd, WM_CLOSE, 0, 0);
      g_menu = keep;
    });
  }
}

void Paint(HWND hwnd) {
  PAINTSTRUCT ps;
  HDC dc = BeginPaint(hwnd, &ps);
  if (!dc) return;
  RECT cr;
  GetClientRect(hwnd, &cr);
  LoadTheme();
  g_hits.clear();
  const double cw = std::abs(cr.right - cr.left), ch = std::abs(cr.bottom - cr.top);
  g_ox = 0;
  Fill(dc, 0, 0, std::max<double>(cw, kWindowW), std::max<double>(ch, kWindowH), kBg);
  g_ox = std::max(0.0, std::floor((cw - kWindowW) / 2));  // centred when docked

  Button(dc, M, 6, 78, 22, g_menu ? "Menu ^" : "Menu v", g_menu, [] { g_menu = !g_menu; });
  if (g_learn) {
    DrawLearn(dc);
  } else if (g_page == MIXER) {
    DrawMixer(dc);
    DrawGrid(dc);
  } else if (g_page == GLOBAL) {
    DrawGlobal(dc);
  } else if (g_page == CLIP) {
    DrawClip(dc);
  } else {
    DrawMain(dc);
    DrawGrid(dc);
  }

  const double w4 = (kWindowW - M * 2 - 15) / 4.0;
  auto page = [](Page p) {
    g_learn = false;
    Engine_CancelLearn(nullptr);
    g_page = g_page == p ? MAIN : p;
  };
  static const Col aud{0.25, 0.55, 0.65}, print{0.75, 0.45, 0.15};
  Button(dc, M, 364, w4, 30, "Mixer", !g_learn && g_page == MIXER, [page] { page(MIXER); });
  Button(dc, M + (w4 + 5), 364, w4, 30, S.audition ? "Audition" : "Print", true, [] { Engine_ToggleAudition(); }, nullptr,
         S.audition ? &aud : &print);
  Button(dc, M + (w4 + 5) * 2, 364, w4, 30, "Global", !g_learn && g_page == GLOBAL, [page] { page(GLOBAL); });
  Button(dc, M + (w4 + 5) * 3, 364, w4, 30, "Clip", !g_learn && g_page == CLIP, [page] { page(CLIP); });
  if (g_menu) DrawMenu(dc);
  if (!g_copy_guid.empty()) Text(dc, g_f11, M, 250, 300, 14, "Copy: drop on a cell", {1, 1, 0});
  EndPaint(hwnd, &ps);
}

void OnDropFiles(HDROP hd) {
  POINT pt = {0, 0};
  DragQueryPoint(hd, &pt);
  if (g_page != MAIN || g_learn) return;
  const auto tracks = Tracks();
  int lane = -1;
  for (int i = 0; i < kViewLimit; ++i)
    if (pt.y >= TOP + i * (RECT_H + 5) && pt.y <= TOP + i * (RECT_H + 5) + RECT_H) lane = i;
  int idx = lane >= 0 ? (int)std::floor(S.scroll_y) + lane : TrackNumber(GetSelectedTrack(nullptr, 0)) - 1;
  const UINT n = DragQueryFile(hd, 0xFFFFFFFF, nullptr, 0);
  for (UINT f = 0; f < n; ++f, ++idx) {  // several files fill consecutive cells
    char path[4096] = {0};
    DragQueryFile(hd, f, path, sizeof(path));
    if (idx >= 0 && idx < (int)tracks.size()) AssignFileToCell(TrackGuid(tracks[idx]), path);
  }
  SaveCellMemory();
}

void DeleteFonts() {
  for (HFONT* f : {&g_f10, &g_f11, &g_f11b, &g_f13b, &g_f14}) {
    if (*f) DeleteObject(*f);
    *f = nullptr;
  }
}

void SaveWindowState() {
  if (!g_hwnd) return;
  SetExtState(kWinExt, "dockmode", g_docked ? "1" : "0", true);
  if (!g_docked) {
    RECT r;
    if (GetWindowRect(g_hwnd, &r)) {
      char buf[32];
      snprintf(buf, sizeof(buf), "%d", (int)r.left);
      SetExtState(kWinExt, "x", buf, true);
      snprintf(buf, sizeof(buf), "%d", (int)std::min(r.top, r.bottom));
      SetExtState(kWinExt, "y", buf, true);
    }
  }
}

INT_PTR CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
  const int x = (short)LOWORD(lp) - (int)g_ox, y = (short)HIWORD(lp);
  switch (msg) {
    case WM_INITDIALOG: {
      auto font = [](int h, int w) { return CreateFont(h, 0, 0, 0, w, 0, 0, 0, 0, 0, 0, 0, 0, "Arial"); };
      g_f10 = font(10, 400); g_f11 = font(11, 400); g_f11b = font(11, 700); g_f13b = font(13, 700); g_f14 = font(14, 700);
      if (GetToggleCommandState && GetToggleCommandState(40041) == 1) {
        Main_OnCommand(40041, 0);
        g_restore_xfade = true;
      }
      SetTimer(hwnd, 1, 10, nullptr);  // extra engine ticks between REAPER's ~30 Hz timer
      return 0;
    }
    case WM_TIMER:
      Engine_Tick();
      return 0;
    case WM_PAINT:
      Paint(hwnd);
      return 0;
    case WM_LBUTTONDOWN:
    case WM_RBUTTONDOWN: {
      SetFocus(hwnd);
      SetCapture(hwnd);
      for (size_t i = g_hits.size(); i-- > 0;) {
        const Hit h = g_hits[i];
        if (x < h.x || x >= h.x + h.w || y < h.y || y >= h.y + h.h) continue;
        if (msg == WM_LBUTTONDOWN && h.left) h.left(x, y, (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0);
        if (msg == WM_RBUTTONDOWN && h.right) h.right();
        break;
      }
      UI_Redraw();
      return 0;
    }
    case WM_MOUSEMOVE:
      if (g_drag) { g_drag(x, y); UI_Redraw(); }
      return 0;
    case WM_LBUTTONUP:
    case WM_RBUTTONUP:
      ReleaseCapture();
      g_drag = nullptr;
      Engine_ReleaseHeld();
      if (!g_copy_guid.empty()) {
        const auto tracks = Tracks();
        for (int i = 0; i < kViewLimit; ++i) {
          const int idx = (int)std::floor(S.scroll_y) + i, top = TOP + i * (RECT_H + 5);
          if (y >= top && y < top + RECT_H && idx < (int)tracks.size() && TrackGuid(tracks[idx]) != g_copy_guid)
            CopyCellTo(g_copy_guid, TrackGuid(tracks[idx]));
        }
        g_copy_guid.clear();
      }
      UI_Redraw();
      if (!S.learn_mode) SetFocus(GetMainHwnd());  // REAPER shortcuts keep working
      return 0;
    case WM_MOUSEWHEEL:
      S.scroll_y = ClampScroll(S.scroll_y - (short)HIWORD(wp) / 120.0);
      UI_Redraw();
      return 0;
    case WM_KEYDOWN:
      if (wp == VK_ESCAPE && S.learn_mode) Engine_CancelLearn("MIDI learn cancelled.\n");
      return 0;
    case WM_DROPFILES:
      OnDropFiles((HDROP)wp);
      DragFinish((HDROP)wp);
      UI_Redraw();
      return 0;
    case WM_USER + 1001:
      UI_Recreate(wp != 0);
      return 0;
    case WM_CLOSE:
      UI_Close();
      return 0;
    case WM_DESTROY:
      KillTimer(hwnd, 1);
      if (g_hwnd == hwnd) {
        SaveWindowState();
        if (g_docked) DockWindowRemove(hwnd);
        g_hwnd = nullptr;
      }
      g_drag = nullptr;
      g_hits.clear();
      DeleteFonts();
      if (!g_recreating) {
        if (g_restore_xfade && GetToggleCommandState(40041) == 0) Main_OnCommand(40041, 0);
        g_restore_xfade = false;
        Engine_Close();
        RefreshToolbar2(0, g_cmd_toggle);
      }
      return 0;
  }
  return 0;
}

}  // namespace

bool UI_IsOpen() { return g_hwnd != nullptr; }

void UI_Redraw() {
  if (g_hwnd && IsWindowVisible(g_hwnd)) InvalidateRect(g_hwnd, nullptr, FALSE);
}

static void CreateWindowInMode(bool docked) {
  g_docked = docked;
  g_hwnd = CreateDialogParam(g_hInst, MAKEINTRESOURCE(IDD_CONSOLELOOPER), GetMainHwnd(), WndProc, 0);
  if (!g_hwnd) return;
  if (docked) {
    DockWindowAddEx(g_hwnd, "Console Looper", kDockIdent, true);
  } else {
    // floating (default): remembered position if we have one
    const char* xs = GetExtState(kWinExt, "x");
    const char* ys = GetExtState(kWinExt, "y");
    if (xs && *xs && ys && *ys) {
      const int x = atoi(xs), y = atoi(ys);
      if (x > -3000 && x < 10000 && y > -3000 && y < 10000)
        SetWindowPos(g_hwnd, nullptr, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    }
  }
  ShowWindow(g_hwnd, SW_SHOW);
  if (docked) DockWindowActivate(g_hwnd);
}

void UI_Open() {
  if (g_hwnd) {
    if (g_docked) DockWindowActivate(g_hwnd);
    return;
  }
  Engine_Open();
  const char* d = GetExtState(kWinExt, "dockmode");
  CreateWindowInMode(d && d[0] == '1');  // floating unless the user chose to dock it
  if (!g_hwnd) {
    Engine_Close();
    return;
  }
  RefreshToolbar2(0, g_cmd_toggle);
}

// Switch between floating and docked without stopping the engine.
void UI_Recreate(bool docked) {
  if (!g_hwnd) return;
  g_recreating = true;
  DestroyWindow(g_hwnd);  // WM_DESTROY saves the old mode's state
  SetExtState(kWinExt, "dockmode", docked ? "1" : "0", true);
  CreateWindowInMode(docked);
  g_recreating = false;
  if (!g_hwnd) {  // couldn't rebuild: shut down cleanly
    Engine_Close();
    RefreshToolbar2(0, g_cmd_toggle);
  }
}

void UI_Close() {
  if (g_hwnd) DestroyWindow(g_hwnd);
}

void UI_Toggle() {
  if (g_hwnd) UI_Close();
  else UI_Open();
}

}  // namespace cl

#ifndef _WIN32
// macOS: SWELL dialog resource (what mac_resgen would generate from an .rc).
// Client size 350x402 px; scale 1.0 so the numbers are pixels.
SWELL_DEFINE_DIALOG_RESOURCE_BEGIN(IDD_CONSOLELOOPER,
                                   SWELL_DLG_WS_FLIPPED | SWELL_DLG_WS_NOAUTOSIZE |
                                       SWELL_DLG_WS_OPAQUE |
                                       SWELL_DLG_WS_DROPTARGET,
                                   "Console Looper", 350, 402, 1.0)
BEGIN
END
SWELL_DEFINE_DIALOG_RESOURCE_END(IDD_CONSOLELOOPER)
#endif
