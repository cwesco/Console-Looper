// Console Looper - window (SWELL, dockable via REAPER's docker API).
// Layout, colours and mouse behaviour follow Draw_Interface() in the Lua script.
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
#include <functional>
#include <cstdlib>
#include <cstring>
#include <vector>

extern HINSTANCE g_hInst;

namespace cl {
void UI_Recreate(bool docked);
namespace {

HWND g_hwnd = nullptr;
int g_mx = 0, g_my = 0;      // mouse, in layout coordinates (client minus origin)
double g_ox = 0, g_oy = 0;   // layout origin: centres the UI inside a docker
bool g_left_down = false;

HFONT g_f14 = nullptr, g_f11 = nullptr, g_f14b = nullptr, g_f16b = nullptr, g_f11b = nullptr, g_f10b = nullptr;

const char* kDockIdent = "ConsoleLooperWindow";
const char* kWinExt = "ConsoleLooperExt";

// ---- colours (Lua COL table) ------------------------------------------------
struct Col { double r, g, b; };
const Col BG{0.10, 0.10, 0.11}, GRID{0.14, 0.14, 0.15}, TXT{0.70, 0.70, 0.72},
    ACCENT{0.35, 0.45, 0.55}, EMPTY{0.18, 0.18, 0.19};

// gfx.set(r,g,b,a) alpha-blends over what is already there; GDI doesn't, so the
// blend is done by hand against the known underlying colour.
Col Over(const Col& fg, double a, const Col& bg) {
  return {fg.r * a + bg.r * (1 - a), fg.g * a + bg.g * (1 - a), fg.b * a + bg.b * (1 - a)};
}
// ---- themes (v5.7) ------------------------------------------------------------
const char* const kThemeNames[] = {"Default", "REAPER", "Able", "Bit", "Adaptive"};
int g_theme = -1;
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
  const Col c = Themed(in);
  auto q = [](double v) { return (int)(std::max(0.0, std::min(1.0, v)) * 255.0 + 0.5); };
  return RGB(q(c.r), q(c.g), q(c.b));
}

void FillRaw(HDC dc, double x, double y, double w, double h, const Col& c) {
  HBRUSH b = CreateSolidBrush(CR(c));
  RECT r = {(int)std::lround(x), (int)std::lround(y), (int)std::lround(x + w), (int)std::lround(y + h)};
  FillRect(dc, &r, b);
  DeleteObject(b);
}
void Fill(HDC dc, double x, double y, double w, double h, const Col& c) { FillRaw(dc, x + g_ox, y + g_oy, w, h, c); }
void Frame(HDC dc, double x, double y, double w, double h, int t, const Col& c) {
  Fill(dc, x, y, w, t, c);
  Fill(dc, x, y + h - t, w, t, c);
  Fill(dc, x, y, t, h, c);
  Fill(dc, x + w - t, y, t, h, c);
}
void Dot(HDC dc, int cx, int cy, int rad, const Col& c) {
  HBRUSH b = CreateSolidBrush(CR(c));
  HPEN p = CreatePen(PS_SOLID, 1, CR(c));
  HGDIOBJ ob = SelectObject(dc, b), op = SelectObject(dc, p);
  cx += (int)g_ox;
  cy += (int)g_oy;
  Ellipse(dc, cx - rad, cy - rad, cx + rad + 1, cy + rad + 1);
  SelectObject(dc, ob);
  SelectObject(dc, op);
  DeleteObject(b);
  DeleteObject(p);
}
void TextAt(HDC dc, HFONT f, int x, int y, int w, const char* s, const Col& c) {
  SelectObject(dc, f);
  SetBkMode(dc, TRANSPARENT);
  SetTextColor(dc, CR(c));
  RECT r = {x + (int)g_ox, y + (int)g_oy, x + (int)g_ox + w, y + (int)g_oy + 24};
  DrawText(dc, Upper(s).c_str(), -1, &r, DT_LEFT | DT_TOP | DT_NOPREFIX | DT_SINGLELINE);
}
void TextCentered(HDC dc, HFONT f, double x, double y, double w, double h, const char* s, const Col& c) {
  SelectObject(dc, f);
  SetBkMode(dc, TRANSPARENT);
  SetTextColor(dc, CR(c));
  RECT r = {(int)(x + g_ox), (int)(y + g_oy), (int)(x + g_ox + w), (int)(y + g_oy + h)};
  DrawText(dc, Upper(s).c_str(), -1, &r, DT_CENTER | DT_VCENTER | DT_NOPREFIX | DT_SINGLELINE);
}

// ---- geometry (identical numbers to the Lua layout) ---------------------------
struct Geo {
  int margin = 11, sb_w = 12, rect_h = 52, stop_btn_w = 30, load_btn_w = 16;
  int btn_gap = 5, btn_h = 30, grid_y = 252;
  int list_w, stop_x, cell_w, load_x, sb_x, sb_total_h;
  double btn_w;
  Geo() {
    list_w = kWindowW - margin * 2 - sb_w - 6;
    stop_x = margin + list_w - stop_btn_w;
    cell_w = stop_x - margin - load_btn_w - 2;
    load_x = margin + cell_w + 2;
    sb_x = kWindowW - margin - sb_w;
    sb_total_h = rect_h * kViewLimit + 5 * (kViewLimit - 1);
    btn_w = (kWindowW - margin * 2 - 5 * 3) / 4.0;
  }
  int LaneY(int lane) const { return 15 + (lane - 1) * (rect_h + 5); }
  double BtnX(int i) const { return margin + (i % 4) * (btn_w + btn_gap); }
  double BtnY(int i) const { return grid_y + (i / 4) * (btn_h + btn_gap); }
  // v4.5: the Rec button (index 6) is narrower and has a bar-length slider beside it
  double BtnW(int i) const { return i == 6 ? std::floor(btn_w * 0.58) : btn_w; }
  double SliderX() const { return BtnX(6) + BtnW(6) + 3; }
  double SliderW() const { return btn_w - BtnW(6) - 3; }
  // extra-controls panel (docked only): row 0 = 4 buttons, row 1 = two wide fade sliders
  double PanelY(int row) const { return kWindowH + 2 + row * (btn_h + btn_gap); }
  double FadeSliderX(int k) const { return margin + k * 2 * (btn_w + btn_gap); }
  double FadeSliderW() const { return 2 * btn_w + btn_gap; }
  // per-clip settings panel (docked only), under the global panel
  double ClipHeaderY() const { return PanelY(2) + btn_h + 10; }
  double ClipRowY(int r) const { return ClipHeaderY() + 18 + r * (btn_h + btn_gap); }
};

std::vector<MediaTrack*> Tracks() {
  std::vector<MediaTrack*> v;
  const int n = CountTracks(nullptr);
  for (int i = 0; i < n; ++i) v.push_back(GetTrack(nullptr, i));
  return v;
}

MediaTrack* LaneTrack(const std::vector<MediaTrack*>& t, int lane) {
  const int idx = (int)std::floor(S.scroll_y) + lane;
  return (idx >= 1 && idx <= (int)t.size()) ? t[idx - 1] : nullptr;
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

const char* ButtonLabel(int b) {
  switch (b) {
    case 1: return "+";
    case 2: return "Grab";
    case 3: return "Launch 4";
    case 4: return "Up";
    case 5: return Now() - S.delete_armed_at < 1.5 ? "Sure?" : "-";
    case 6: return "Clear Sel";
    case 7:
      if (S.recording_session && S.recording_session->manual_stop) return "Stop...";
      if (S.is_recording_active) return "Stop";
      return "Rec";
    case 8: return "Down";
    case 9: return "< Start";
    case 10: return S.pending_transport_stop ? "Stopping..." : "Stop";
    case 11: return "Play";
    case 12: return "End >";
  }
  return "";
}

int g_slider = 0;  // 0 none, 1 record bars, 2 fade in, 3 fade out, 4 follow chance, 5 follow time, 6 gain, 7 pitch
bool g_cells_dirty = false;       // clip settings changed while dragging a slider: save on release
std::string g_pressed_guid;       // cell under the mouse button (for Gate / Repeat release)

// The selected cell's settings (the red-outlined lane), or null when it holds no clip.
ClipSettings* SelClip(std::string* name_out = nullptr) {
  MediaTrack* sel = GetSelectedTrack(nullptr, 0);
  if (!sel) return nullptr;
  auto it = S.staged.find(TrackGuid(sel));
  if (it == S.staged.end() || it->second.path.empty()) return nullptr;
  if (name_out) *name_out = it->second.name;
  return &it->second.cs;
}

// Pop-up list at a layout position; returns the chosen index or -1.
int ChooseMenu(double lx, double ly, const std::vector<std::string>& items, int current) {
  if (!g_hwnd || items.empty()) return -1;
  HMENU m = CreatePopupMenu();
  for (size_t i = 0; i < items.size(); ++i) {
    MENUITEMINFO mi = {0};
    mi.cbSize = sizeof(mi);
    mi.fMask = MIIM_TYPE | MIIM_ID | MIIM_STATE;
    mi.fType = MFT_STRING;
    mi.fState = ((int)i == current) ? MFS_CHECKED : 0;
    mi.wID = (unsigned)i + 1;
    mi.dwTypeData = const_cast<char*>(items[i].c_str());
    InsertMenuItem(m, (int)i, TRUE, &mi);
  }
  POINT p = {(LONG)(lx + g_ox), (LONG)(ly + g_oy)};
  ClientToScreen(g_hwnd, &p);
  const int cmd = TrackPopupMenu(m, TPM_RETURNCMD | TPM_NONOTIFY, p.x, p.y, 0, g_hwnd, nullptr);
  DestroyMenu(m);
  return cmd > 0 ? cmd - 1 : -1;
}
bool g_docked = false;       // we registered the window with REAPER's docker
bool g_docked_eff = false;   // the window really is in a docker (REAPER may have docked it itself)
bool g_recreating = false;   // window is being rebuilt (float <-> dock); keep the engine running

int FadeMsFromPct(double pct) { return (int)std::lround(pct * pct * 500.0); }  // fine control at short fades
double PctFromFadeMs(int ms) { return std::sqrt(std::max(0, ms) / 500.0); }

void UpdateSlider(int which, int x) {
  if (which != 1) return;
  const Geo g;
  const double pct = std::max(0.0, std::min(1.0, (x - g.SliderX()) / g.SliderW()));
  const int bars = std::max(1, std::min(16, (int)std::floor(pct * 15.99) + 1));
  if (bars != S.record_bar_length) {
    S.record_bar_length = bars;
    SettingsChanged();
  }
}

// ---- input --------------------------------------------------------------------
// ============================ docked panels ==================================================
// When docked, the free space left and right of the main block holds the extra controls:
// the global ones on the left, the selected clip's settings on the right - as knobs, LED
// buttons and pickers with small graphics that follow the values. If the dock is too narrow
// for that, the two panels are stacked below the main block instead.
struct PanelLayout {
  bool active = false;  // panels are shown at all
  bool side = true;
  double lx = 0, ly = 0, lw = 0, lh = 0;  // left panel, in layout coordinates (main block = 0,0 .. 350,325)
  double rx = 0, ry = 0, rw = 0, rh = 0;  // right panel
};
PanelLayout g_lay;
int g_knob = -1;          // widget index being dragged
int g_knob_y0 = 0;
double g_knob_v0 = 0.0;

void UpdateLayout(HWND hwnd) {
  RECT cr;
  GetClientRect(hwnd, &cr);
  const double cw = std::abs(cr.right - cr.left), ch = std::abs(cr.bottom - cr.top);
  g_ox = std::max(0.0, std::floor((cw - kWindowW) / 2.0));
  // Decide from what REAPER is really doing, not just from our own flag
  g_docked_eff = g_docked;
  {
    bool floating = false;
    if (g_hwnd && DockIsChildOfDock(g_hwnd, &floating) >= 0) g_docked_eff = true;
  }
  const double gap = 12.0;
  double total_h = kWindowH;
  g_lay = PanelLayout();
  const double side = g_ox - 2 * gap;  // free width beside the main block, minus margins
  if (side >= 330.0) {                 // enough room: panels left and right (docked or a wide floating window)
    const double w = std::min(side, 520.0);
    g_lay.active = true;
    g_lay.side = true;
    g_lay.lx = -(gap + w); g_lay.ly = 0; g_lay.lw = w; g_lay.lh = kWindowH;
    g_lay.rx = kWindowW + gap; g_lay.ry = 0; g_lay.rw = w; g_lay.rh = kWindowH;
  } else if (g_docked_eff) {           // docked but narrow: stack the panels below
    const double w = std::max(330.0, std::min(cw - 2 * gap, 520.0));
    g_lay.active = true;
    g_lay.side = false;
    g_lay.lx = (kWindowW - w) / 2; g_lay.ly = kWindowH + gap; g_lay.lw = w; g_lay.lh = 250;
    g_lay.rx = g_lay.lx; g_lay.ry = g_lay.ly + g_lay.lh + gap; g_lay.rw = w; g_lay.rh = 225;
    total_h = g_lay.ry + g_lay.rh;
  }
  g_oy = std::max(0.0, std::floor((ch - total_h) / 2.0));
}

struct Widget {
  enum Kind { Button, Knob, Seg, Menu } kind = Button;
  double x = 0, y = 0, w = 0, h = 0;
  std::string label;
  std::function<std::string()> text;                 // button / menu text, knob value text
  std::function<bool()> led;                         // LED state (null = no LED)
  std::function<bool()> enabled;                     // null = always
  std::function<void()> click;
  std::function<double()> get;                       // knob, 0..1
  std::function<void(double)> set;
  std::function<void()> reset;                       // right-click on a knob
  double center = -1.0;                              // bipolar knob: value of the centre detent
  bool two_tone = false;                             // knob arc split into A / B colours
  std::function<void(HDC, double, double, double, double)> glyph;  // knob: cx,cy,r,v   menu: x,y,w,h
  std::vector<std::string> opts;                     // segmented picker
  std::function<std::vector<std::string>()> items;   // menu
  std::function<int()> cur;
  std::function<void(int)> pick;
  int learn_id = 0;
  const char* learn_name = "";
  int wid = 0;                                       // stable id (for hit/drag)
};

struct Flow {
  double x0, y0, maxw, cx, cy, rowh = 0;
  Flow(double px, double py, double w) : x0(px), y0(py), maxw(w), cx(px), cy(py) {}
  void Place(double w, double h, double& ox, double& oy) {
    if (cx > x0 && cx + w > x0 + maxw) { cx = x0; cy += rowh + 6; rowh = 0; }
    ox = cx; oy = cy; cx += w + 6; rowh = std::max(rowh, h);
  }
  void NewRow() { if (cx > x0) { cx = x0; cy += rowh + 6; rowh = 0; } }
};

std::string Fmt(const char* f, double a) { char b[64]; snprintf(b, sizeof(b), f, a); return b; }
std::string FmtI(const char* f, int a) { char b[64]; snprintf(b, sizeof(b), f, a); return b; }

void Line(HDC dc, double x1, double y1, double x2, double y2, const Col& c, int w) {
  HPEN p = CreatePen(PS_SOLID, w, CR(c));
  HGDIOBJ op = SelectObject(dc, p);
  MoveToEx(dc, (int)std::lround(x1 + g_ox), (int)std::lround(y1 + g_oy), nullptr);
  LineTo(dc, (int)std::lround(x2 + g_ox), (int)std::lround(y2 + g_oy));
  SelectObject(dc, op);
  DeleteObject(p);
}

// Arc in math degrees (counter-clockwise from +x), drawn as short segments.
void ArcStroke(HDC dc, double cx, double cy, double r, double a0, double a1, const Col& c, int w) {
  if (std::fabs(a1 - a0) < 0.01) return;
  HPEN p = CreatePen(PS_SOLID, w, CR(c));
  HGDIOBJ op = SelectObject(dc, p);
  const double step = a1 > a0 ? 4.0 : -4.0;
  const double rad = 3.14159265358979 / 180.0;
  bool first = true;
  for (double a = a0;; a += step) {
    if ((step > 0 && a > a1) || (step < 0 && a < a1)) a = a1;
    const int px = (int)std::lround(cx + g_ox + r * std::cos(a * rad)), py = (int)std::lround(cy + g_oy - r * std::sin(a * rad));
    if (first) { MoveToEx(dc, px, py, nullptr); first = false; } else { LineTo(dc, px, py); }
    if (a == a1) break;
  }
  SelectObject(dc, op);
  DeleteObject(p);
}

double KnobAngle(double v) { return 225.0 - 270.0 * v; }

void BuildWidgets(std::vector<Widget>& v) {
  v.clear();
  if (!g_lay.active) return;
  const double kBtnH = 28, kKnobW = 72, kKnobH = 84;
  int next_id = 1;
  auto sel_ok = []() { return SelClip() != nullptr; };

  auto add = [&](Widget w) { w.wid = next_id++; v.push_back(std::move(w)); };
  auto button = [&](Flow& f, double w, const char* label, std::function<void()> click, int learn_id = 0,
                    const char* lname = "", std::function<bool()> led = nullptr, std::function<bool()> en = nullptr) {
    Widget x; x.kind = Widget::Button; x.w = w; x.h = kBtnH; f.Place(w, kBtnH, x.x, x.y);
    x.label = label; x.click = click; x.learn_id = learn_id; x.learn_name = lname; x.led = led; x.enabled = en;
    add(x);
  };
  auto knob = [&](Flow& f, const char* label, std::function<double()> get, std::function<void(double)> set,
                  std::function<void()> reset, std::function<std::string()> text, std::function<bool()> en = nullptr,
                  double center = -1.0) {
    Widget x; x.kind = Widget::Knob; x.w = kKnobW; x.h = kKnobH; f.Place(kKnobW, kKnobH, x.x, x.y);
    x.label = label; x.get = get; x.set = set; x.reset = reset; x.text = text; x.enabled = en; x.center = center;
    add(x);
    return (int)v.size() - 1;
  };

  // ---------------- left: global controls ----------------
  {
    Flow f(g_lay.lx + 10, g_lay.ly + 26, g_lay.lw - 20);
    button(f, 80, "Undo Rec", [] { Engine_DoAction(23); }, 23, "Undo Rec");
    button(f, 80, "Stop All", [] { Engine_DoAction(28); }, 28, "Stop all clips");
    button(f, 80, "Warp", [] { Engine_DoAction(27); }, 27, "Auto-warp toggle", [] { return S.auto_warp; });
    button(f, 80, "MIDI Keys", [] { S.midi_keys_on = !S.midi_keys_on; SettingsChanged(); }, 0, "", [] { return S.midi_keys_on; });
    button(f, 80, "Map Keys", [] { Engine_QuickMapKeys(); });
    f.NewRow();
    {  // launch / stop quantise with a little grid graphic
      Widget x; x.kind = Widget::Menu; x.w = 200; x.h = kBtnH; f.Place(x.w, x.h, x.x, x.y);
      x.text = [] { return std::string("Quantize: ") + QuantLabel(S.quant_index); };
      x.items = [] { std::vector<std::string> it; for (int i = 0; i < QuantCount(); ++i) it.push_back(QuantLabel(i)); return it; };
      x.cur = [] { return S.quant_index; };
      x.pick = [](int i) { S.quant_index = i; SettingsChanged(); };
      x.learn_id = 24; x.learn_name = "Quantize cycle";
      x.glyph = [](HDC dc, double gx, double gy, double gw, double gh) {
        static const int ticks[] = {0, 16, 8, 4, 2, 1, 1};
        const int n = ticks[std::max(0, std::min(S.quant_index, 6))];
        const double x0 = gx + gw - 82, x1 = gx + gw - 30, my = gy + gh / 2;
        Line(dc, x0, my + 7, x1, my + 7, Col{0.3, 0.3, 0.32}, 1);
        for (int i = 0; i < n; ++i) {
          const double tx = x0 + (n > 1 ? (x1 - x0) * i / (double)n : 0.0);
          Line(dc, tx, my + 7, tx, my + 7 - (i == 0 ? 12 : 7), Col{0.55, 0.7, 0.85}, 1);
        }
      };
      add(x);
    }
    f.NewRow();
    knob(f, "FADE IN", [] { return PctFromFadeMs(S.fade_in_ms); },
         [](double p) { S.fade_in_ms = FadeMsFromPct(p); g_cells_dirty = true; },
         [] { S.fade_in_ms = 10; g_cells_dirty = true; }, [] { return FmtI("%d ms", S.fade_in_ms); });
    v.back().glyph = [](HDC dc, double cx, double cy, double, double p) {  // rising ramp
      const double L = 4 + 20 * p;
      Line(dc, cx - 11, cy + 7, cx - 11 + L, cy - 7, Col{0.6, 0.8, 0.95}, 2);
      Line(dc, cx - 11 + L, cy - 7, cx + 11, cy - 7, Col{0.6, 0.8, 0.95}, 2);
    };
    knob(f, "FADE OUT", [] { return PctFromFadeMs(S.fade_out_ms); },
         [](double p) { S.fade_out_ms = FadeMsFromPct(p); g_cells_dirty = true; },
         [] { S.fade_out_ms = 10; g_cells_dirty = true; }, [] { return FmtI("%d ms", S.fade_out_ms); });
    v.back().glyph = [](HDC dc, double cx, double cy, double, double p) {  // falling ramp
      const double L = 4 + 20 * p;
      Line(dc, cx - 11, cy - 7, cx + 11 - L, cy - 7, Col{0.6, 0.8, 0.95}, 2);
      Line(dc, cx + 11 - L, cy - 7, cx + 11, cy + 7, Col{0.6, 0.8, 0.95}, 2);
    };
    knob(f, "REC LENGTH", [] { return (S.record_bar_length - 1) / 15.0; },
         [](double p) { S.record_bar_length = std::max(1, std::min(16, (int)std::lround(p * 15.0) + 1)); g_cells_dirty = true; },
         [] { S.record_bar_length = 2; g_cells_dirty = true; },
         [] { return FmtI(S.record_bar_length == 1 ? "%d bar" : "%d bars", S.record_bar_length); });
    v.back().glyph = [](HDC dc, double cx, double cy, double, double) {  // one tick per bar
      const int n = S.record_bar_length;
      for (int i = 0; i < n; ++i) {
        const double tx = cx - 11 + 22.0 * i / std::max(1, n - 1 + (n == 1 ? 1 : 0));
        Line(dc, tx, cy - 7, tx, cy + 7, Col{0.9, 0.45, 0.4}, 1);
      }
    };
    f.NewRow();
    button(f, kKnobW + 6, "Fade In", [] { Engine_DoAction(25); }, 25, "Fade In toggle", [] { return S.fade_on_launch; });
    v.back().h = 24;
    button(f, kKnobW + 6, "Fade Out", [] { Engine_DoAction(26); }, 26, "Fade Out toggle", [] { return S.fade_on_stop; });
    v.back().h = 24;
  }

  // ---------------- right: the selected clip ----------------
  {
    Flow f(g_lay.rx + 10, g_lay.ry + 26, g_lay.rw - 20);
    {  // launch mode: four pills
      Widget x; x.kind = Widget::Seg; x.w = 200; x.h = 28; f.Place(x.w, x.h, x.x, x.y);
      for (int i = 0; i < LM_COUNT; ++i) x.opts.push_back(LaunchModeLabel(i));
      x.enabled = sel_ok;
      x.cur = [] { ClipSettings* c = SelClip(); return c ? c->mode : 0; };
      x.pick = [](int i) { ClipSettings* c = SelClip(); if (c) { c->mode = i; SaveCellMemory(); } };
      add(x);
    }
    button(f, 80, "Legato", [] { ClipSettings* c = SelClip(); if (c) { c->legato = !c->legato; SaveCellMemory(); } }, 0, "",
           [] { ClipSettings* c = SelClip(); return c && c->legato; }, sel_ok);
    v.back().h = 28;
    f.NewRow();
    {  // quantise override
      Widget x; x.kind = Widget::Menu; x.w = 110; x.h = 28; f.Place(x.w, x.h, x.x, x.y);
      x.enabled = sel_ok;
      x.text = [] { ClipSettings* c = SelClip(); return std::string("Q: ") + (c && c->quant >= 0 ? QuantLabel(c->quant) : "Global"); };
      x.items = [] {
        std::vector<std::string> it = {std::string("Global (") + QuantLabel(S.quant_index) + ")"};
        for (int i = 0; i < QuantCount(); ++i) it.push_back(QuantLabel(i));
        return it;
      };
      x.cur = [] { ClipSettings* c = SelClip(); return c ? c->quant + 1 : 0; };
      x.pick = [](int i) { ClipSettings* c = SelClip(); if (c) { c->quant = i - 1; SaveCellMemory(); } };
      add(x);
    }
    {  // warp override: Global / Off / On
      Widget x; x.kind = Widget::Seg; x.w = 150; x.h = 28; f.Place(x.w, x.h, x.x, x.y);
      x.opts = {"Warp: Glob", "Off", "On"};
      x.enabled = sel_ok;
      x.cur = [] { ClipSettings* c = SelClip(); return c ? c->warp : 0; };
      x.pick = [](int i) { ClipSettings* c = SelClip(); if (c) { c->warp = i; SaveCellMemory(); } };
      add(x);
    }
    f.NewRow();
    for (int ab = 0; ab < 2; ++ab) {  // follow actions A and B
      Widget x; x.kind = Widget::Menu; x.w = 120; x.h = 28; f.Place(x.w, x.h, x.x, x.y);
      x.enabled = sel_ok;
      x.text = [ab] { ClipSettings* c = SelClip(); return std::string(ab ? "B: " : "A: ") + FollowActionLabel(c ? (ab ? c->fa_b : c->fa_a) : 0); };
      x.items = [] { std::vector<std::string> it; for (int i = 0; i < FA_COUNT; ++i) it.push_back(FollowActionLabel(i)); return it; };
      x.cur = [ab] { ClipSettings* c = SelClip(); return c ? (ab ? c->fa_b : c->fa_a) : 0; };
      x.pick = [ab](int i) { ClipSettings* c = SelClip(); if (c) { (ab ? c->fa_b : c->fa_a) = i; SaveCellMemory(); } };
      add(x);
    }
    f.NewRow();
    int k;
    k = knob(f, "CHANCE A/B", [] { ClipSettings* c = SelClip(); return c ? c->fa_chance / 100.0 : 1.0; },
             [](double p) { ClipSettings* c = SelClip(); if (c) { c->fa_chance = (int)std::lround(p * 100.0); g_cells_dirty = true; } },
             [] { ClipSettings* c = SelClip(); if (c) { c->fa_chance = 100; g_cells_dirty = true; } },
             [] { ClipSettings* c = SelClip(); return FmtI("A%d", c ? c->fa_chance : 100) + FmtI(" B%d", c ? 100 - c->fa_chance : 0); }, sel_ok);
    v[k].two_tone = true;
    k = knob(f, "FOLLOW", [] { ClipSettings* c = SelClip(); return c ? c->fa_bars / 32.0 : 0.0; },
             [](double p) { ClipSettings* c = SelClip(); if (c) { c->fa_bars = (int)std::lround(p * 32.0); g_cells_dirty = true; } },
             [] { ClipSettings* c = SelClip(); if (c) { c->fa_bars = 0; g_cells_dirty = true; } },
             [] { ClipSettings* c = SelClip(); return !c || c->fa_bars == 0 ? std::string("Off") : FmtI(c->fa_bars == 1 ? "%d bar" : "%d bars", c->fa_bars); }, sel_ok);
    v[k].glyph = [](HDC dc, double cx, double cy, double, double) {  // bars before the action fires
      ClipSettings* c = SelClip();
      const int n = c ? std::min(c->fa_bars, 12) : 0;
      for (int i = 0; i < n; ++i) {
        const double tx = cx - 11 + 22.0 * i / std::max(1, n - 1 + (n == 1 ? 1 : 0));
        Line(dc, tx, cy - 6, tx, cy + 6, Col{0.95, 0.75, 0.3}, 1);
      }
    };
    knob(f, "GAIN", [] { ClipSettings* c = SelClip(); return c ? (c->gain_db + 24.0) / 36.0 : 24.0 / 36.0; },
         [](double p) {
           ClipSettings* c = SelClip();
           if (!c) return;
           double db = std::round((-24.0 + p * 36.0) * 2.0) / 2.0;
           if (std::fabs(db) < 0.5) db = 0.0;
           c->gain_db = db;
           g_cells_dirty = true;
         },
         [] { ClipSettings* c = SelClip(); if (c) { c->gain_db = 0.0; g_cells_dirty = true; } },
         [] { ClipSettings* c = SelClip(); return Fmt("%+.1f dB", c ? c->gain_db : 0.0); }, sel_ok, 24.0 / 36.0);
    knob(f, "PITCH", [] { ClipSettings* c = SelClip(); return c ? (c->transpose + 12.0) / 24.0 : 0.5; },
         [](double p) { ClipSettings* c = SelClip(); if (c) { c->transpose = (int)std::lround(-12.0 + p * 24.0); g_cells_dirty = true; } },
         [] { ClipSettings* c = SelClip(); if (c) { c->transpose = 0; g_cells_dirty = true; } },
         [] { ClipSettings* c = SelClip(); return FmtI("%+d st", c ? c->transpose : 0); }, sel_ok, 0.5);
  }
}

bool WidgetEnabled(const Widget& w) { return !w.enabled || w.enabled(); }

void DrawWidget(HDC dc, const Widget& w) {
  const bool en = WidgetEnabled(w);
  const double dim = en ? 1.0 : 0.4;
  const bool learning = S.learn_mode && w.learn_id > 0 && S.learn_target == w.learn_id;
  const bool flashing = w.learn_id > 0 && S.flash_id == w.learn_id && Now() - S.flash_time < 0.1;
  const Col edge{0.24, 0.24, 0.26};
  switch (w.kind) {
    case Widget::Button:
    case Widget::Menu: {
      Col c = flashing ? Over(ACCENT, 0.8, BG) : GRID;
      Fill(dc, w.x, w.y, w.w, w.h, c);
      Frame(dc, w.x, w.y, w.w, w.h, 1, edge);
      double tx = w.x;
      double tw = w.w;
      if (w.led) {  // LED
        const bool on = w.led();
        Dot(dc, (int)(w.x + 11), (int)(w.y + w.h / 2), 5, on ? Col{0.3, 0.9, 0.45} : Col{0.2, 0.2, 0.22});
        if (on) Dot(dc, (int)(w.x + 11), (int)(w.y + w.h / 2), 2, Col{0.85, 1.0, 0.9});
        tx += 18; tw -= 18;
      }
      const std::string t = w.kind == Widget::Menu && w.text ? w.text() : w.label;
      if (w.kind == Widget::Menu) {
        TextAt(dc, g_f11b, (int)(w.x + 10), (int)(w.y + w.h / 2 - 7), (int)(w.w - 24), t.c_str(), Over(TXT, 0.9 * dim, c));
        const double cx = w.x + w.w - 12, cy = w.y + w.h / 2;  // caret
        Line(dc, cx - 4, cy - 2, cx, cy + 3, Over(TXT, 0.8 * dim, c), 2);
        Line(dc, cx, cy + 3, cx + 4, cy - 2, Over(TXT, 0.8 * dim, c), 2);
        if (w.glyph) w.glyph(dc, w.x, w.y, w.w, w.h);
      } else {
        TextCentered(dc, g_f11b, tx, w.y, tw, w.h, t.c_str(), Over(TXT, 0.9 * dim, c));
      }
      break;
    }
    case Widget::Seg: {
      const int n = (int)w.opts.size();
      const int cur = w.cur ? w.cur() : 0;
      const double pw = w.w / n;
      for (int i = 0; i < n; ++i) {
        const Col c = (i == cur) ? Over(ACCENT, en ? 0.85 : 0.35, BG) : GRID;
        Fill(dc, w.x + i * pw, w.y, pw - 1, w.h, c);
        TextCentered(dc, g_f10b, w.x + i * pw, w.y, pw - 1, w.h, w.opts[i].c_str(), Over(i == cur ? Col{1, 1, 1} : TXT, 0.9 * dim, c));
      }
      Frame(dc, w.x, w.y, w.w, w.h, 1, edge);
      break;
    }
    case Widget::Knob: {
      const double v = std::max(0.0, std::min(1.0, w.get ? w.get() : 0.0));
      const double cx = w.x + w.w / 2, cy = w.y + 34, r = 22;
      TextCentered(dc, g_f10b, w.x - 6, w.y, w.w + 12, 13, w.label.c_str(), Over(TXT, 0.85 * dim, BG));
      Dot(dc, (int)cx, (int)cy, (int)r, Col{0.12, 0.12, 0.13});
      ArcStroke(dc, cx, cy, r - 2, KnobAngle(0.0), KnobAngle(1.0), Col{0.27, 0.27, 0.30}, 3);
      const Col accent = Over(ACCENT, en ? 1.0 : 0.4, BG);
      if (w.two_tone) {
        ArcStroke(dc, cx, cy, r - 2, KnobAngle(0.0), KnobAngle(v), accent, 3);
        ArcStroke(dc, cx, cy, r - 2, KnobAngle(v), KnobAngle(1.0), Over(Col{0.9, 0.55, 0.2}, en ? 0.9 : 0.35, BG), 3);
      } else if (w.center >= 0.0) {
        Line(dc, cx + (r - 6) * std::cos(KnobAngle(w.center) * 0.0174533), cy - (r - 6) * std::sin(KnobAngle(w.center) * 0.0174533),
             cx + (r + 1) * std::cos(KnobAngle(w.center) * 0.0174533), cy - (r + 1) * std::sin(KnobAngle(w.center) * 0.0174533), Col{0.6, 0.6, 0.62}, 1);
        ArcStroke(dc, cx, cy, r - 2, KnobAngle(w.center), KnobAngle(v), accent, 3);
      } else {
        ArcStroke(dc, cx, cy, r - 2, KnobAngle(0.0), KnobAngle(v), accent, 3);
      }
      const double a = KnobAngle(v) * 0.0174533;  // rim tick
      Line(dc, cx + (r - 13) * std::cos(a), cy - (r - 13) * std::sin(a), cx + (r - 5) * std::cos(a), cy - (r - 5) * std::sin(a),
           Over(Col{1, 1, 1}, 0.95 * dim, BG), 2);
      if (w.glyph && en) w.glyph(dc, cx, cy, r, v);
      const std::string t = w.text ? w.text() : "";
      TextCentered(dc, g_f10b, w.x - 6, w.y + 62, w.w + 12, 16, t.c_str(), Over(Col{1, 1, 1}, 0.9 * dim, BG));
      break;
    }
  }
  if (learning) Frame(dc, w.x, w.y, w.w + 1, w.h + 1, 1, Col{1, 1, 0});
}

bool WidgetHit(const Widget& w, int x, int y) { return x >= w.x && x < w.x + w.w && y >= w.y && y < w.y + w.h; }

bool PanelLeftDown(int x, int y) {
  if (!g_lay.active) return false;
  std::vector<Widget> ws;
  BuildWidgets(ws);
  for (size_t i = 0; i < ws.size(); ++i) {
    Widget& w = ws[i];
    if (!WidgetHit(w, x, y)) continue;
    if (!WidgetEnabled(w)) return true;
    switch (w.kind) {
      case Widget::Button: if (w.click) w.click(); break;
      case Widget::Seg: {
        const int n = (int)w.opts.size();
        const int k = std::max(0, std::min(n - 1, (int)((x - w.x) / (w.w / n))));
        if (w.pick) w.pick(k);
        break;
      }
      case Widget::Menu: {
        const int ch = ChooseMenu(w.x, w.y + w.h, w.items ? w.items() : std::vector<std::string>(), w.cur ? w.cur() : 0);
        if (ch >= 0 && w.pick) w.pick(ch);
        ReleaseCapture();  // the menu is modal: leave no stuck mouse state
        g_left_down = false;
        break;
      }
      case Widget::Knob:
        g_knob = (int)i;
        g_knob_y0 = y;
        g_knob_v0 = w.get ? w.get() : 0.0;
        break;
    }
    return true;
  }
  return false;
}

bool PanelRightDown(int x, int y) {
  if (!g_lay.active) return false;
  std::vector<Widget> ws;
  BuildWidgets(ws);
  for (Widget& w : ws) {
    if (!WidgetHit(w, x, y)) continue;
    if (w.learn_id > 0) {
      Engine_EnterLearn(w.learn_id, w.learn_name);
    } else if (w.kind == Widget::Knob && w.reset && WidgetEnabled(w)) {
      w.reset();  // right-click a knob = back to its default
      SaveCellMemory();
      g_cells_dirty = false;
    } else {
      return false;  // let the window's context menu open
    }
    return true;
  }
  return false;
}

void PanelDrag(int y) {
  if (g_knob < 0 || !g_left_down) return;
  std::vector<Widget> ws;
  BuildWidgets(ws);
  if (g_knob >= (int)ws.size()) return;
  Widget& w = ws[g_knob];
  if (w.set) w.set(std::max(0.0, std::min(1.0, g_knob_v0 + (g_knob_y0 - y) / 160.0)));
}

void PaintPanels(HDC dc) {
  if (!g_lay.active) return;
  const Col panel{0.115, 0.115, 0.125}, edge{0.2, 0.2, 0.22};
  Fill(dc, g_lay.lx, g_lay.ly, g_lay.lw, g_lay.lh, panel);
  Frame(dc, g_lay.lx, g_lay.ly, g_lay.lw, g_lay.lh, 1, edge);
  Fill(dc, g_lay.rx, g_lay.ry, g_lay.rw, g_lay.rh, panel);
  Frame(dc, g_lay.rx, g_lay.ry, g_lay.rw, g_lay.rh, 1, edge);
  TextAt(dc, g_f11b, (int)(g_lay.lx + 12), (int)(g_lay.ly + 6), (int)g_lay.lw - 24, "GLOBAL", Over(TXT, 0.9, panel));
  std::string cname;
  const bool has = SelClip(&cname) != nullptr;
  const std::string head = has ? "CLIP  -  " + cname : std::string("CLIP  -  select a cell that holds a clip");
  TextAt(dc, g_f11b, (int)(g_lay.rx + 12), (int)(g_lay.ry + 6), (int)g_lay.rw - 24, head.c_str(), Over(TXT, has ? 0.9 : 0.5, panel));
  std::vector<Widget> ws;
  BuildWidgets(ws);
  for (const Widget& w : ws) DrawWidget(dc, w);
}

void OnLeftDown(int x, int y) {
  if (x >= kWindowW - 62 && x <= kWindowW - 10 && y >= 1 && y <= 14) {  // Dock / Float
    PostMessage(g_hwnd, WM_USER + 1001, g_docked_eff ? 0 : 1, 0);
    return;
  }
  const Geo g;
  const auto tracks = Tracks();
  for (int i = 1; i <= kViewLimit; ++i) {
    MediaTrack* tr = LaneTrack(tracks, i);
    if (!tr) continue;
    const int yp = g.LaneY(i);
    if (!(y > yp && y < yp + g.rect_h)) continue;
    const std::string guid = TrackGuid(tr);
    if (x >= g.stop_x && x <= g.margin + g.list_w) {
      if (S.staged.count(guid)) {
        StopCell(tr, guid);
        S.flash_id = 99;
        S.flash_time = Now();
      }
    } else if (x >= g.load_x && x < g.load_x + g.load_btn_w) {
      LoadClipDialog(guid);
    } else if (x >= g.margin && x < g.load_x) {
      const bool copy_mod = (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;  // Cmd on macOS
      if (copy_mod && S.staged.count(guid)) {
        S.cell_drag_source_guid = guid;
      } else {
        SetOnlyTrackSelected(tr);
        g_pressed_guid = guid;
        Engine_CellPress(tr, guid);
      }
    }
  }
  for (int i = 0; i < 12; ++i) {
    const double bx = g.BtnX(i), by = g.BtnY(i), bw = g.BtnW(i);
    if (x > bx && x < bx + bw && y > by && y < by + g.btn_h) Engine_DoAction(i + 1);
    if (i == 6 && x >= g.SliderX() && x <= g.SliderX() + g.SliderW() && y >= by && y <= by + g.btn_h) {
      g_slider = 1;
      UpdateSlider(1, x);
    }
  }
  PanelLeftDown(x, y);
}

void OnLeftUp(int x, int y) {
  if (!g_pressed_guid.empty()) {  // Gate / Repeat launch modes need the release
    Engine_CellRelease(g_pressed_guid);
    g_pressed_guid.clear();
  }
  g_knob = -1;
  if (g_cells_dirty) {
    g_cells_dirty = false;
    SaveCellMemory();
  }
  if (S.cell_drag_source_guid.empty()) return;
  const Geo g;
  const auto tracks = Tracks();
  if (S.staged.count(S.cell_drag_source_guid)) {
    for (int i = 1; i <= kViewLimit; ++i) {
      const int yp = g.LaneY(i);
      if (x >= g.margin && x < g.load_x && y > yp && y < yp + g.rect_h) {
        MediaTrack* dst = LaneTrack(tracks, i);
        if (dst) {
          const std::string dg = TrackGuid(dst);
          if (dg != S.cell_drag_source_guid) CopyCellTo(S.cell_drag_source_guid, dg);
        }
      }
    }
  }
  S.cell_drag_source_guid.clear();
}

// returns true when the click was consumed (learn target); false -> show context menu
bool OnRightDown(int x, int y) {
  const Geo g;
  const auto tracks = Tracks();
  for (int i = 1; i <= kViewLimit; ++i) {
    if (!LaneTrack(tracks, i)) continue;
    const int yp = g.LaneY(i);
    if (!(y > yp && y < yp + g.rect_h)) continue;
    char label[64];
    if (x >= g.stop_x && x <= g.margin + g.list_w) {
      snprintf(label, sizeof(label), "Cell %d STOP", i);
      Engine_EnterLearn(16 + i, label);
      return true;
    } else if (x >= g.load_x && x < g.load_x + g.load_btn_w) {
      return true;  // load button has no learn action
    } else if (x >= g.margin && x < g.load_x) {
      snprintf(label, sizeof(label), "Cell %d LAUNCH", i);
      Engine_EnterLearn(12 + i, label);
      return true;
    }
  }
  if (x >= g.sb_x && x <= g.sb_x + g.sb_w && y >= 15 && y <= 15 + g.sb_total_h) {
    if (y < 15 + g.sb_total_h / 2.0) Engine_EnterLearn(21, "Scrollbar UP");
    else Engine_EnterLearn(22, "Scrollbar DOWN");
    return true;
  }
  for (int i = 0; i < 12; ++i) {
    const double bx = g.BtnX(i), by = g.BtnY(i);
    if (x > bx && x < bx + g.BtnW(i) && y > by && y < by + g.btn_h) {
      char label[32];
      snprintf(label, sizeof(label), "Button %d", i + 1);
      Engine_EnterLearn(i + 1, label);
      return true;
    }
  }
  if (PanelRightDown(x, y)) return true;
  return false;
}

void OnDropFiles(HDROP hd) {
  POINT pt = {0, 0};
  DragQueryPoint(hd, &pt);
  pt.x -= (LONG)g_ox;
  pt.y -= (LONG)g_oy;
  const Geo g;
  const auto tracks = Tracks();
  const UINT n = DragQueryFile(hd, 0xFFFFFFFF, nullptr, 0);
  bool any = false;
  for (UINT f = 0; f < n; ++f) {
    char path[4096] = {0};
    DragQueryFile(hd, f, path, sizeof(path));
    for (int i = 1; i <= kViewLimit; ++i) {
      const int yp = g.LaneY(i);
      if (pt.y >= yp && pt.y <= yp + g.rect_h) {
        MediaTrack* tr = LaneTrack(tracks, i);
        if (tr) {
          AssignFileToCell(TrackGuid(tr), path);
          any = true;
        }
      }
    }
  }
  if (any) SaveCellMemory();
}

// ---- painting -----------------------------------------------------------------
void Paint(HWND hwnd) {
  PAINTSTRUCT ps;
  HDC dc = BeginPaint(hwnd, &ps);
  if (!dc) return;

  RECT cr;
  GetClientRect(hwnd, &cr);
  LoadTheme();
  UpdateLayout(hwnd);
  FillRaw(dc, 0, 0, std::max<double>(std::abs(cr.right - cr.left), kWindowW), std::max<double>(std::abs(cr.bottom - cr.top), kWindowH), BG);

  const Geo g;
  const auto tracks = Tracks();
  const double now = Now();
  const double pulse = (std::sin(now * 8) + 1) / 2;
  const bool playing = (GetPlayState() & 1) != 0;
  const double play_pos = GetPlayPosition();
  MediaTrack* sel = GetSelectedTrack(nullptr, 0);

  for (int i = 1; i <= kViewLimit; ++i) {
    MediaTrack* tr = LaneTrack(tracks, i);
    if (!tr) continue;
    const int tr_idx = (int)std::floor(S.scroll_y) + i;
    const std::string guid = TrackGuid(tr);
    const int yp = g.LaneY(i);

    auto it = S.staged.find(guid);
    const Staged* st = (it != S.staged.end()) ? &it->second : nullptr;

    bool is_playing_now = false;
    if (st && st->last_end && st->item_len && playing)
      is_playing_now = play_pos >= (*st->last_end - *st->item_len) && play_pos <= *st->last_end;

    const int native = GetTrackColor(tr);
    Col cell = EMPTY;
    if (is_playing_now) {
      cell = Over(ACCENT, 0.4 + pulse * 0.4, BG);
    } else if (native != 0) {
      int r = 0, gg = 0, b = 0;
      ColorFromNative(native, &r, &gg, &b);
      cell = Over(Col{r / 255.0, gg / 255.0, b / 255.0}, 0.6, BG);
    }
    Fill(dc, g.margin, yp, g.cell_w, g.rect_h, cell);

    if (sel == tr) Frame(dc, g.margin, yp, g.cell_w, g.rect_h, 2, Col{1, 0, 0});

    char tbuf[32];
    snprintf(tbuf, sizeof(tbuf), "Track %d", tr_idx);
    TextAt(dc, g_f11, g.margin + 8, yp + 2, 80, tbuf, Col{1, 1, 1});
    char tname[256] = "";
    GetSetMediaTrackInfo_String(tr, "P_NAME", tname, false);
    if (tname[0] && Upper(tname) != Upper(tbuf))
      TextAt(dc, g_f11, g.margin + 62, yp + 2, g.cell_w - 90, ("[" + std::string(tname) + "]").c_str(), Col{1, 1, 1});
    const bool missing = st && CellMissing(*st);
    if (st && !missing && !st->path.empty()) {
      const auto& pk = Peaks(st->path);
      for (size_t k = 0; k < pk.size(); ++k) {
        const double wx = g.margin + 2 + k * (g.cell_w - 4.0) / pk.size(), mid = yp + 25.0;
        const double top = mid - pk[k].second * 10.0;
        Fill(dc, wx, top, 2, std::max(1.0, mid - pk[k].first * 10.0 - top), Over(Col{0.68, 0.74, 0.84}, 0.6, cell));
      }
    }

    const Col strip = Over(Col{0, 0, 0}, 0.3, cell);
    Fill(dc, g.margin + 8, yp + 35, g.cell_w - 16, 13, strip);
    {
      std::string label = st ? st->name : std::string("[Empty]");
      if (missing) label = "MISSING: " + label;
      if (st && st->warp_rate && !st->stopped) {
        char wb[32];
        snprintf(wb, sizeof(wb), "  (warp %.2fx)", 1.0 / *st->warp_rate);
        label += wb;
      }
      TextAt(dc, g_f11, g.margin + 11, yp + 36, g.cell_w - 22, label.c_str(),
             missing ? Col{1.0, 0.35, 0.3} : Over(Col{1, 1, 1}, st ? 0.8 : 0.3, strip));
    }

    // load (+) button
    Fill(dc, g.load_x, yp, g.load_btn_w, g.rect_h, GRID);
    TextCentered(dc, g_f14b, g.load_x, yp, g.load_btn_w, g.rect_h, "+", Over(Col{1, 1, 1}, 0.8, GRID));

    // stop (X) button
    const bool is_active = st && st->last_end && play_pos < *st->last_end;
    const Col stop_col{is_active ? 0.6 : 0.2, 0.1, 0.1};
    Fill(dc, g.stop_x, yp, g.stop_btn_w, g.rect_h, stop_col);
    TextCentered(dc, g_f16b, g.stop_x, yp, g.stop_btn_w, g.rect_h, "X", Over(Col{1, 1, 1}, 0.8, stop_col));

    if (st && !st->path.empty()) Dot(dc, g.margin + g.cell_w - 8, yp + 7, 3, Col{1, 0.8, 0});

    // clip progress through the current pass (or a blinking bar while queued for its launch point)
    if (st && st->last_end && st->item_len && *st->item_len > 0 && !st->stopped && playing) {
      const double pass_start = *st->last_end - *st->item_len;
      if (play_pos >= pass_start) {
        const double frac = std::max(0.0, std::min(1.0, (play_pos - pass_start) / *st->item_len));
        Fill(dc, g.margin, yp + g.rect_h - 4, g.cell_w * frac, 3, Over(Col{1, 1, 1}, 0.85, cell));
      } else {
        Fill(dc, g.margin, yp + g.rect_h - 4, g.cell_w, 3, Over(Col{1, 1, 1}, 0.15 + 0.5 * pulse, cell));
      }
    }
    // small tags: launch mode, legato, follow actions
    if (st && !st->path.empty()) {
      std::string tag;
      if (st->cs.mode == LM_GATE) tag += "G ";
      else if (st->cs.mode == LM_TOGGLE) tag += "T ";
      else if (st->cs.mode == LM_REPEAT) tag += "R ";
      if (st->cs.legato) tag += "L ";
      if (st->cs.fa_bars > 0 && (st->cs.fa_a != FA_NONE || st->cs.fa_b != FA_NONE)) tag += "FA";
      if (!tag.empty())
        TextAt(dc, g_f10b, g.margin + g.cell_w - 62, yp + 14, 48, tag.c_str(), Over(Col{1, 0.8, 0}, 0.9, cell));
    }

    if (S.learn_mode) {
      if (S.learn_target == 12 + i) Frame(dc, g.margin, yp, g.cell_w + 1, g.rect_h + 1, 1, Col{1, 1, 0});
      if (S.learn_target == 16 + i) Frame(dc, g.stop_x, yp, g.stop_btn_w + 1, g.rect_h + 1, 1, Col{1, 1, 0});
    }
  }

  if (!S.cell_drag_source_guid.empty()) {
    auto it = S.staged.find(S.cell_drag_source_guid);
    if (it != S.staged.end()) {
      std::string s = "Copy: " + (it->second.name.empty() ? std::string("clip") : it->second.name);
      TextAt(dc, g_f11, g_mx + 12, g_my + 12, 240, s.c_str(), Col{1, 1, 0});
    }
  }

  // scrollbar
  Fill(dc, g.sb_x, 15, g.sb_w, g.sb_total_h, GRID);
  const int nt = (int)tracks.size();
  if (nt > kViewLimit) {
    const double handle_h = std::max(10.0, ((double)kViewLimit / nt) * g.sb_total_h);
    const double handle_y = 15 + (S.scroll_y / (nt - kViewLimit)) * (g.sb_total_h - handle_h);
    Fill(dc, g.sb_x + 2, handle_y, g.sb_w - 4, handle_h, Col{0.4, 0.4, 0.4});
  }
  if (S.learn_mode) {
    if (S.learn_target == 21) Frame(dc, g.sb_x, 15, g.sb_w + 1, g.sb_total_h / 2.0 + 1, 1, Col{1, 1, 0});
    else if (S.learn_target == 22)
      Frame(dc, g.sb_x, 15 + g.sb_total_h / 2.0, g.sb_w + 1, g.sb_total_h / 2.0 + 1, 1, Col{1, 1, 0});
  }

  // buttons
  for (int i = 0; i < 12; ++i) {
    const int b = i + 1;
    const double bx = g.BtnX(i), by = g.BtnY(i), bw = g.BtnW(i);
    const bool flashing = (S.flash_id == b && now - S.flash_time < 0.1);
    const bool is_rec = (b == 7 && S.is_recording_active);
    const bool settling = S.recording_session && S.recording_session->manual_stop;
    const bool pend_stop = (b == 10 && S.pending_transport_stop.has_value()) || (b == 7 && settling);
    Col c = GRID;
    if (pend_stop) c = Col{0.8, 0.6, 0.1};
    else if (is_rec) c = Col{0.8, 0.2, 0.2};
    else if (flashing) c = Over(ACCENT, 0.8, BG);
    Fill(dc, bx, by, bw, g.btn_h, c);
    if (S.learn_mode && S.learn_target == b) Frame(dc, bx, by, bw + 1, g.btn_h + 1, 1, Col{1, 1, 0});
    TextCentered(dc, g_f11b, bx, by, bw, g.btn_h, ButtonLabel(b), Over(TXT, 0.8, c));

    if (b == 7) {  // record-length slider ("4b")
      const double sx = g.SliderX(), sw = g.SliderW();
      Fill(dc, sx, by, sw, g.btn_h, EMPTY);
      const double fill_w = std::floor(((S.record_bar_length - 1) / 15.0) * sw);
      Fill(dc, sx, by, fill_w, g.btn_h, Over(ACCENT, 0.6, EMPTY));
      Frame(dc, sx, by, sw, g.btn_h, 1, GRID);
      char sb[16];
      snprintf(sb, sizeof(sb), "%db", S.record_bar_length);
      TextCentered(dc, g_f10b, sx, by, sw, g.btn_h, sb, Over(Col{1, 1, 1}, 0.9, EMPTY));
    }
  }

  PaintPanels(dc);
  {  // Dock / Float toggle (top-right of the main block)
    const char* lbl = g_docked_eff ? "Float" : "Dock";
    Fill(dc, kWindowW - 62, 1, 52, 13, GRID);
    TextCentered(dc, g_f10b, kWindowW - 62, 1, 52, 13, lbl, Over(TXT, 0.85, GRID));
  }

  EndPaint(hwnd, &ps);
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

void ShowContextMenu(HWND hwnd, int x, int y) {
  HMENU m = CreatePopupMenu();
  struct Item { const char* text; bool checked; };
  const Item items[4] = {{g_docked_eff ? "Float window (undock)" : "Dock window in Docker", g_docked_eff},
                         {"MIDI keys trigger clips", S.midi_keys_on},
                         {"Quick-map MIDI keys (C D E F launch, G A B C stop)", false},
                         {"Clear MIDI key mappings", false}};
  for (int i = 0; i < 4; ++i) {
    MENUITEMINFO mi = {0};
    mi.cbSize = sizeof(mi);
    mi.fMask = MIIM_TYPE | MIIM_ID | MIIM_STATE;
    mi.fType = MFT_STRING;
    mi.fState = items[i].checked ? MFS_CHECKED : 0;
    mi.wID = (unsigned)i + 1;
    mi.dwTypeData = const_cast<char*>(items[i].text);
    InsertMenuItem(m, i, TRUE, &mi);
  }
  {
    const std::string label = std::string("Theme: ") + kThemeNames[std::max(0, g_theme)] + " (click for next)";
    MENUITEMINFO mi = {0};
    mi.cbSize = sizeof(mi);
    mi.fMask = MIIM_TYPE | MIIM_ID | MIIM_STATE;
    mi.fType = MFT_STRING;
    mi.wID = 5;
    mi.dwTypeData = const_cast<char*>(label.c_str());
    InsertMenuItem(m, 4, TRUE, &mi);
  }
  POINT p = {x, y};
  ClientToScreen(hwnd, &p);
  const int cmd = TrackPopupMenu(m, TPM_RETURNCMD | TPM_NONOTIFY, p.x, p.y, 0, hwnd, nullptr);
  DestroyMenu(m);
  if (cmd == 1) {
    PostMessage(hwnd, WM_USER + 1001, g_docked_eff ? 0 : 1, 0);  // handled after this message returns
  } else if (cmd == 2) {
    S.midi_keys_on = !S.midi_keys_on;
    SettingsChanged();
  } else if (cmd == 3) {
    Engine_QuickMapKeys();
  } else if (cmd == 4) {
    Engine_ClearKeyMap();
  } else if (cmd == 5) {
    g_theme = (g_theme + 1) % 5;
    SetExtState("ConsoleLooperTheme", "name", kThemeNames[g_theme], true);
    InvalidateRect(hwnd, nullptr, FALSE);
  }
}

INT_PTR CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
  switch (msg) {
    case WM_INITDIALOG:
      g_f14 = CreateFont(14, 0, 0, 0, 400, 0, 0, 0, 0, 0, 0, 0, 0, "Arial");
      g_f11 = CreateFont(11, 0, 0, 0, 400, 0, 0, 0, 0, 0, 0, 0, 0, "Arial");
      g_f14b = CreateFont(14, 0, 0, 0, 700, 0, 0, 0, 0, 0, 0, 0, 0, "Arial");
      g_f16b = CreateFont(16, 0, 0, 0, 700, 0, 0, 0, 0, 0, 0, 0, 0, "Arial");
      g_f11b = CreateFont(11, 0, 0, 0, 700, 0, 0, 0, 0, 0, 0, 0, 0, "Arial");
      g_f10b = CreateFont(10, 0, 0, 0, 700, 0, 0, 0, 0, 0, 0, 0, 0, "Arial");
      return 0;
    case WM_PAINT:
      Paint(hwnd);
      return 0;
    case WM_ERASEBKGND:
      return 1;
    case WM_LBUTTONDOWN:
      SetFocus(hwnd);
      SetCapture(hwnd);
      g_left_down = true;
      g_mx = (short)LOWORD(lp) - (int)g_ox;
      g_my = (short)HIWORD(lp) - (int)g_oy;
      OnLeftDown(g_mx, g_my);
      UI_Redraw();
      return 0;
    case WM_LBUTTONUP:
      g_mx = (short)LOWORD(lp) - (int)g_ox;
      g_my = (short)HIWORD(lp) - (int)g_oy;
      if (g_left_down) {
        g_left_down = false;
        ReleaseCapture();
      }
      g_slider = 0;
      OnLeftUp(g_mx, g_my);
      UI_Redraw();
      if (!S.learn_mode) SetFocus(GetMainHwnd());  // REAPER shortcuts keep working
      return 0;
    case WM_RBUTTONDOWN:
      SetFocus(hwnd);
      g_mx = (short)LOWORD(lp) - (int)g_ox;
      g_my = (short)HIWORD(lp) - (int)g_oy;
      if (!OnRightDown(g_mx, g_my)) ShowContextMenu(hwnd, (short)LOWORD(lp), (short)HIWORD(lp));
      UI_Redraw();
      return 0;
    case WM_USER + 1001:
      UI_Recreate(wp != 0);
      return 0;
    case WM_MOUSEMOVE:
      g_mx = (short)LOWORD(lp) - (int)g_ox;
      g_my = (short)HIWORD(lp) - (int)g_oy;
      if (g_slider && g_left_down) UpdateSlider(g_slider, g_mx);
      if (g_knob >= 0) PanelDrag(g_my);
      if (!S.cell_drag_source_guid.empty() || g_slider || g_knob >= 0) UI_Redraw();
      return 0;
    case WM_SIZE:
      UI_Redraw();
      return 0;
    case WM_MOUSEWHEEL: {
      const short delta = (short)HIWORD(wp);
      if (delta != 0) {
        S.scroll_y = ClampScroll(S.scroll_y - (delta / 120.0));
        UI_Redraw();
      }
      return 0;
    }
    case WM_KEYDOWN:
      if (wp == VK_ESCAPE && S.learn_mode) {
        Engine_CancelLearn("MIDI learn cancelled.\n");
      } else if (!S.learn_mode) {
        if (wp == VK_UP || wp == VK_LEFT) Engine_DoAction(4);
        else if (wp == VK_DOWN || wp == VK_RIGHT) Engine_DoAction(8);
      }
      UI_Redraw();
      return 0;
    case WM_DROPFILES:
      OnDropFiles((HDROP)wp);
      DragFinish((HDROP)wp);
      UI_Redraw();
      return 0;
    case WM_CLOSE:
      UI_Close();
      return 0;
    case WM_DESTROY:
      if (g_hwnd == hwnd) {
        SaveWindowState();
        if (g_docked) DockWindowRemove(hwnd);
        g_hwnd = nullptr;
      }
      for (HFONT* f : {&g_f14, &g_f11, &g_f14b, &g_f16b, &g_f11b, &g_f10b}) {
        if (*f) DeleteObject(*f);
        *f = nullptr;
      }
      if (!g_recreating) {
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
// Client size 350x325 px; scale 1.0 so the numbers are pixels.
SWELL_DEFINE_DIALOG_RESOURCE_BEGIN(IDD_CONSOLELOOPER,
                                   SWELL_DLG_WS_FLIPPED | SWELL_DLG_WS_NOAUTOSIZE |
                                       SWELL_DLG_WS_OPAQUE | SWELL_DLG_WS_RESIZABLE |
                                       SWELL_DLG_WS_DROPTARGET,
                                   "Console Looper", 350, 325, 1.0)
BEGIN
END
SWELL_DEFINE_DIALOG_RESOURCE_END(IDD_CONSOLELOOPER)
#endif
