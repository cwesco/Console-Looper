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
const int kBlockH = 560;     // layout height incl. the extra-controls panel (docked only)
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
COLORREF CR(const Col& c) {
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
  DrawText(dc, s, -1, &r, DT_LEFT | DT_TOP | DT_NOPREFIX | DT_SINGLELINE);
}
void TextCentered(HDC dc, HFONT f, double x, double y, double w, double h, const char* s, const Col& c) {
  SelectObject(dc, f);
  SetBkMode(dc, TRANSPARENT);
  SetTextColor(dc, CR(c));
  RECT r = {(int)(x + g_ox), (int)(y + g_oy), (int)(x + g_ox + w), (int)(y + g_oy + h)};
  DrawText(dc, s, -1, &r, DT_CENTER | DT_VCENTER | DT_NOPREFIX | DT_SINGLELINE);
}

// ---- geometry (identical numbers to the Lua layout) ---------------------------
struct Geo {
  int margin = 11, sb_w = 12, rect_h = 44, stop_btn_w = 30, load_btn_w = 16;
  int btn_gap = 5, btn_h = 30, grid_y = 220;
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
  double PanelY(int row) const { return 327 + row * (btn_h + btn_gap); }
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

const char* ButtonLabel(int b) {
  switch (b) {
    case 1: return "+";
    case 2: return "Grab";
    case 3: return "Launch 4";
    case 4: return "Up";
    case 5: return "-";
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
bool g_docked = false;       // true when registered with REAPER's docker
bool g_recreating = false;   // window is being rebuilt (float <-> dock); keep the engine running

int FadeMsFromPct(double pct) { return (int)std::lround(pct * pct * 500.0); }  // fine control at short fades
double PctFromFadeMs(int ms) { return std::sqrt(std::max(0, ms) / 500.0); }

void UpdateSlider(int which, int x) {
  const Geo g;
  if (which == 1) {
    const double pct = std::max(0.0, std::min(1.0, (x - g.SliderX()) / g.SliderW()));
    const int bars = std::max(1, std::min(16, (int)std::floor(pct * 15.99) + 1));
    if (bars != S.record_bar_length) {
      S.record_bar_length = bars;
      SettingsChanged();
    }
  } else if (which >= 4) {
    ClipSettings* c = SelClip();
    if (!c) return;
    double sx, sw;
    if (which == 4) { sx = g.FadeSliderX(1); sw = g.FadeSliderW(); }
    else if (which == 5) { sx = g.FadeSliderX(0); sw = g.FadeSliderW(); }
    else { sx = g.BtnX(which == 6 ? 2 : 3); sw = g.btn_w; }
    const double pct = std::max(0.0, std::min(1.0, (x - sx) / sw));
    if (which == 4) {
      c->fa_chance = (int)std::lround(pct * 100.0);
    } else if (which == 5) {
      c->fa_bars = (int)std::lround(pct * 32.0);
    } else if (which == 6) {
      double db = std::round((-24.0 + pct * 36.0) * 2.0) / 2.0;  // 0.5 dB steps
      if (std::fabs(db) < 0.5) db = 0.0;
      c->gain_db = db;
    } else {
      c->transpose = (int)std::lround(-12.0 + pct * 24.0);
    }
    g_cells_dirty = true;
  } else {
    const int k = which == 2 ? 0 : 1;
    const double pct = std::max(0.0, std::min(1.0, (x - g.FadeSliderX(k)) / g.FadeSliderW()));
    const int ms = FadeMsFromPct(pct);
    int& target = (which == 2) ? S.fade_in_ms : S.fade_out_ms;
    if (ms != target) {
      target = ms;
      SettingsChanged();
    }
  }
}

// ---- input --------------------------------------------------------------------
void OnLeftDown(int x, int y) {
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
  if (g_docked) {
    for (int k = 0; k < 4; ++k) {
      const double bx = g.BtnX(k), by = g.PanelY(0);
      if (x > bx && x < bx + g.btn_w && y > by && y < by + g.btn_h) Engine_DoAction(23 + k);
    }
    for (int k = 0; k < 2; ++k) {
      const double sx = g.FadeSliderX(k), sy = g.PanelY(1);
      if (x >= sx && x <= sx + g.FadeSliderW() && y >= sy && y <= sy + g.btn_h) {
        g_slider = 2 + k;
        UpdateSlider(g_slider, x);
      }
    }
    {  // row 2: auto-warp toggle, stop all clips
      const double by = g.PanelY(2);
      if (x > g.BtnX(0) && x < g.BtnX(0) + g.btn_w && y > by && y < by + g.btn_h) Engine_DoAction(27);
      if (x > g.BtnX(1) && x < g.BtnX(1) + g.btn_w && y > by && y < by + g.btn_h) Engine_DoAction(28);
    }
    ClipSettings* c = SelClip();
    if (c) {  // ---- per-clip settings
      auto inside = [&](double bx, double by, double w) { return x > bx && x < bx + w && y > by && y < by + g.btn_h; };
      bool changed = false;
      const double r0 = g.ClipRowY(0), r1 = g.ClipRowY(1), r2 = g.ClipRowY(2);
      if (inside(g.BtnX(0), r0, g.btn_w)) {
        std::vector<std::string> it;
        for (int i = 0; i < LM_COUNT; ++i) it.push_back(LaunchModeLabel(i));
        const int ch = ChooseMenu(g.BtnX(0), r0 + g.btn_h, it, c->mode);
        if (ch >= 0) { c->mode = ch; changed = true; }
      } else if (inside(g.BtnX(1), r0, g.btn_w)) {
        c->legato = !c->legato;
        changed = true;
      } else if (inside(g.BtnX(2), r0, g.btn_w)) {
        std::vector<std::string> it = {std::string("Global (") + QuantLabel(S.quant_index) + ")"};
        for (int i = 0; i < QuantCount(); ++i) it.push_back(QuantLabel(i));
        const int ch = ChooseMenu(g.BtnX(2), r0 + g.btn_h, it, c->quant + 1);
        if (ch >= 0) { c->quant = ch - 1; changed = true; }
      } else if (inside(g.BtnX(3), r0, g.btn_w)) {
        const std::vector<std::string> it = {"Global", "Off", "On"};
        const int ch = ChooseMenu(g.BtnX(3), r0 + g.btn_h, it, c->warp);
        if (ch >= 0) { c->warp = ch; changed = true; }
      } else if (inside(g.BtnX(0), r1, g.btn_w) || inside(g.BtnX(1), r1, g.btn_w)) {
        const bool is_a = inside(g.BtnX(0), r1, g.btn_w);
        std::vector<std::string> it;
        for (int i = 0; i < FA_COUNT; ++i) it.push_back(FollowActionLabel(i));
        const int ch = ChooseMenu(g.BtnX(is_a ? 0 : 1), r1 + g.btn_h, it, is_a ? c->fa_a : c->fa_b);
        if (ch >= 0) { (is_a ? c->fa_a : c->fa_b) = ch; changed = true; }
      } else if (x >= g.FadeSliderX(1) && x <= g.FadeSliderX(1) + g.FadeSliderW() && y >= r1 && y <= r1 + g.btn_h) {
        g_slider = 4;
        UpdateSlider(4, x);
      } else if (x >= g.FadeSliderX(0) && x <= g.FadeSliderX(0) + g.FadeSliderW() && y >= r2 && y <= r2 + g.btn_h) {
        g_slider = 5;
        UpdateSlider(5, x);
      } else if (inside(g.BtnX(2), r2, g.btn_w)) {
        g_slider = 6;
        UpdateSlider(6, x);
      } else if (inside(g.BtnX(3), r2, g.btn_w)) {
        g_slider = 7;
        UpdateSlider(7, x);
      }
      if (changed) {
        SaveCellMemory();
        // a menu is modal: make sure the button state is clean afterwards
        ReleaseCapture();
        g_left_down = false;
      }
    }
  }
}

void OnLeftUp(int x, int y) {
  if (!g_pressed_guid.empty()) {  // Gate / Repeat launch modes need the release
    Engine_CellRelease(g_pressed_guid);
    g_pressed_guid.clear();
  }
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
  if (g_docked) {
    static const char* names[4] = {"Undo Rec", "Quantize", "Fade In toggle", "Fade Out toggle"};
    for (int k = 0; k < 4; ++k) {
      const double bx = g.BtnX(k), by = g.PanelY(0);
      if (x > bx && x < bx + g.btn_w && y > by && y < by + g.btn_h) {
        Engine_EnterLearn(23 + k, names[k]);
        return true;
      }
    }
    {
      const double by = g.PanelY(2);
      if (x > g.BtnX(0) && x < g.BtnX(0) + g.btn_w && y > by && y < by + g.btn_h) {
        Engine_EnterLearn(27, "Auto-warp toggle");
        return true;
      }
      if (x > g.BtnX(1) && x < g.BtnX(1) + g.btn_w && y > by && y < by + g.btn_h) {
        Engine_EnterLearn(28, "Stop all clips");
        return true;
      }
    }
  }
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
  {
    const int cw = cr.right - cr.left, ch = std::abs(cr.bottom - cr.top);
    g_ox = std::max(0, (cw - kWindowW) / 2);                       // centre in the docker
    g_oy = std::max(0, (ch - (g_docked ? kBlockH : kWindowH)) / 2);
    FillRaw(dc, 0, 0, std::max(cw, kWindowW), std::max(ch, kWindowH), BG);
  }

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
    TextAt(dc, g_f14, g.margin + 10, yp + 6, g.cell_w - 20, tbuf, Col{1, 1, 1});

    const Col strip = Over(Col{0, 0, 0}, 0.3, cell);
    Fill(dc, g.margin + 10, yp + 22, g.cell_w - 20, 16, strip);
    {
      std::string label = st ? st->name : std::string("[Empty]");
      if (st && st->warp_rate && !st->stopped) {
        char wb[32];
        snprintf(wb, sizeof(wb), "  (warp %.2fx)", 1.0 / *st->warp_rate);
        label += wb;
      }
      TextAt(dc, g_f11, g.margin + 14, yp + 23, g.cell_w - 28, label.c_str(),
             Over(Col{1, 1, 1}, st ? 0.8 : 0.3, strip));
    }

    // load (+) button
    Fill(dc, g.load_x, yp, g.load_btn_w, g.rect_h, GRID);
    TextCentered(dc, g_f14b, g.load_x, yp, g.load_btn_w, g.rect_h, "+", Over(Col{1, 1, 1}, 0.8, GRID));

    // stop (X) button
    const bool is_active = st && st->last_end && play_pos < *st->last_end;
    const Col stop_col{is_active ? 0.6 : 0.2, 0.1, 0.1};
    Fill(dc, g.stop_x, yp, g.stop_btn_w, g.rect_h, stop_col);
    TextCentered(dc, g_f16b, g.stop_x, yp, g.stop_btn_w, g.rect_h, "X", Over(Col{1, 1, 1}, 0.8, stop_col));

    if (st && !st->path.empty()) Dot(dc, g.margin + g.cell_w - 8, yp + 8, 4, Col{1, 0.8, 0});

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
        TextAt(dc, g_f10b, g.margin + g.cell_w - 62, yp + 6, 48, tag.c_str(), Over(Col{1, 0.8, 0}, 0.9, cell));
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

  if (g_docked) {  // ---- optional controls (shown when docked)
    const double py0 = g.PanelY(0), py1 = g.PanelY(1);
    static char ql[32];
    snprintf(ql, sizeof(ql), "Q: %s", QuantLabel(S.quant_index));
    static char fi[24], fo[24];
    snprintf(fi, sizeof(fi), "Fade In: %s", S.fade_on_launch ? "On" : "Off");
    snprintf(fo, sizeof(fo), "Fade Out: %s", S.fade_on_stop ? "On" : "Off");
    const char* labels[4] = {"Undo Rec", ql, fi, fo};
    for (int k = 0; k < 4; ++k) {
      const int id = 23 + k;
      const double bx = g.BtnX(k);
      const bool flashing = (S.flash_id == id && now - S.flash_time < 0.1);
      const bool on = (id == 25 && S.fade_on_launch) || (id == 26 && S.fade_on_stop);
      Col c = GRID;
      if (flashing) c = Over(ACCENT, 0.8, BG);
      else if (on) c = Over(ACCENT, 0.55, BG);
      Fill(dc, bx, py0, g.btn_w, g.btn_h, c);
      if (S.learn_mode && S.learn_target == id) Frame(dc, bx, py0, g.btn_w + 1, g.btn_h + 1, 1, Col{1, 1, 0});
      TextCentered(dc, g_f11b, bx, py0, g.btn_w, g.btn_h, labels[k], Over(TXT, 0.8, c));
    }
    for (int k = 0; k < 2; ++k) {
      const int ms = k == 0 ? S.fade_in_ms : S.fade_out_ms;
      const double sx = g.FadeSliderX(k), sw = g.FadeSliderW();
      Fill(dc, sx, py1, sw, g.btn_h, EMPTY);
      Fill(dc, sx, py1, std::floor(PctFromFadeMs(ms) * sw), g.btn_h, Over(ACCENT, 0.6, EMPTY));
      Frame(dc, sx, py1, sw, g.btn_h, 1, GRID);
      char t[32];
      snprintf(t, sizeof(t), "%s %d ms", k == 0 ? "In" : "Out", ms);
      TextCentered(dc, g_f10b, sx, py1, sw, g.btn_h, t, Over(Col{1, 1, 1}, 0.9, EMPTY));
    }
    {  // auto-warp toggle
      const double py2 = g.PanelY(2), bx = g.BtnX(0);
      const bool flashing = (S.flash_id == 27 && now - S.flash_time < 0.1);
      Col c = GRID;
      if (flashing) c = Over(ACCENT, 0.8, BG);
      else if (S.auto_warp) c = Over(ACCENT, 0.55, BG);
      Fill(dc, bx, py2, g.btn_w, g.btn_h, c);
      if (S.learn_mode && S.learn_target == 27) Frame(dc, bx, py2, g.btn_w + 1, g.btn_h + 1, 1, Col{1, 1, 0});
      TextCentered(dc, g_f11b, bx, py2, g.btn_w, g.btn_h, S.auto_warp ? "Warp: On" : "Warp: Off", Over(TXT, 0.8, c));
    }
    {  // stop all clips (the transport keeps running)
      const double py2 = g.PanelY(2), bx = g.BtnX(1);
      const bool flashing = (S.flash_id == 28 && now - S.flash_time < 0.1);
      Col c = flashing ? Over(ACCENT, 0.8, BG) : GRID;
      Fill(dc, bx, py2, g.btn_w, g.btn_h, c);
      if (S.learn_mode && S.learn_target == 28) Frame(dc, bx, py2, g.btn_w + 1, g.btn_h + 1, 1, Col{1, 1, 0});
      TextCentered(dc, g_f11b, bx, py2, g.btn_w, g.btn_h, "Stop All", Over(TXT, 0.8, c));
    }

    // ---- per-clip settings for the selected cell
    {
      std::string cname;
      ClipSettings* cs = SelClip(&cname);
      const double hy = g.ClipHeaderY();
      const std::string head = cs ? "Clip: " + cname : std::string("Clip settings - select a cell that holds a clip");
      TextAt(dc, g_f11b, g.margin, (int)hy, kWindowW - 2 * g.margin, head.c_str(), Over(TXT, cs ? 0.9 : 0.5, BG));
      static ClipSettings none;
      const ClipSettings& c = cs ? *cs : none;
      const double dim = cs ? 1.0 : 0.45;
      const double r0 = g.ClipRowY(0), r1 = g.ClipRowY(1), r2 = g.ClipRowY(2);
      auto button = [&](double bx, double by, const char* label, bool on) {
        Col col = on ? Over(ACCENT, 0.55, BG) : GRID;
        Fill(dc, bx, by, g.btn_w, g.btn_h, col);
        TextCentered(dc, g_f10b, bx, by, g.btn_w, g.btn_h, label, Over(TXT, 0.8 * dim, col));
      };
      auto slider = [&](double sx, double sy, double sw, double pct, const char* label) {
        Fill(dc, sx, sy, sw, g.btn_h, EMPTY);
        Fill(dc, sx, sy, std::floor(std::max(0.0, std::min(1.0, pct)) * sw * dim), g.btn_h, Over(ACCENT, 0.6, EMPTY));
        Frame(dc, sx, sy, sw, g.btn_h, 1, GRID);
        TextCentered(dc, g_f10b, sx, sy, sw, g.btn_h, label, Over(Col{1, 1, 1}, 0.9 * dim, EMPTY));
      };
      char b[64];
      snprintf(b, sizeof(b), "Mode: %s", LaunchModeLabel(c.mode));
      button(g.BtnX(0), r0, b, false);
      button(g.BtnX(1), r0, c.legato ? "Legato: On" : "Legato: Off", c.legato);
      snprintf(b, sizeof(b), "Q: %s", c.quant < 0 ? "Global" : QuantLabel(c.quant));
      button(g.BtnX(2), r0, b, c.quant >= 0);
      snprintf(b, sizeof(b), "Warp: %s", c.warp == 0 ? "Global" : (c.warp == 1 ? "Off" : "On"));
      button(g.BtnX(3), r0, b, c.warp != 0);
      snprintf(b, sizeof(b), "A: %s", FollowActionLabel(c.fa_a));
      button(g.BtnX(0), r1, b, c.fa_a != FA_NONE);
      snprintf(b, sizeof(b), "B: %s", FollowActionLabel(c.fa_b));
      button(g.BtnX(1), r1, b, c.fa_b != FA_NONE);
      snprintf(b, sizeof(b), "Chance  A %d%% / B %d%%", c.fa_chance, 100 - c.fa_chance);
      slider(g.FadeSliderX(1), r1, g.FadeSliderW(), c.fa_chance / 100.0, b);
      if (c.fa_bars > 0) snprintf(b, sizeof(b), "Follow after %d bar%s", c.fa_bars, c.fa_bars == 1 ? "" : "s");
      else snprintf(b, sizeof(b), "Follow actions: Off");
      slider(g.FadeSliderX(0), r2, g.FadeSliderW(), c.fa_bars / 32.0, b);
      snprintf(b, sizeof(b), "%+.1f dB", c.gain_db);
      slider(g.BtnX(2), r2, g.btn_w, (c.gain_db + 24.0) / 36.0, b);
      snprintf(b, sizeof(b), "%+d st", c.transpose);
      slider(g.BtnX(3), r2, g.btn_w, (c.transpose + 12.0) / 24.0, b);
    }
  }

  EndPaint(hwnd, &ps);
}

void SaveWindowState() {
  if (!g_hwnd) return;
  SetExtState(kWinExt, "docked", g_docked ? "1" : "0", true);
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
  const Item items[4] = {{"Dock window in Docker", g_docked},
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
  POINT p = {x, y};
  ClientToScreen(hwnd, &p);
  const int cmd = TrackPopupMenu(m, TPM_RETURNCMD | TPM_NONOTIFY, p.x, p.y, 0, hwnd, nullptr);
  DestroyMenu(m);
  if (cmd == 1) {
    PostMessage(hwnd, WM_USER + 1001, g_docked ? 0 : 1, 0);  // handled after this message returns
  } else if (cmd == 2) {
    S.midi_keys_on = !S.midi_keys_on;
    SettingsChanged();
  } else if (cmd == 3) {
    Engine_QuickMapKeys();
  } else if (cmd == 4) {
    Engine_ClearKeyMap();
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
      if (!S.cell_drag_source_guid.empty() || g_slider) UI_Redraw();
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
  const char* d = GetExtState(kWinExt, "docked");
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
  SetExtState(kWinExt, "docked", docked ? "1" : "0", true);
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
