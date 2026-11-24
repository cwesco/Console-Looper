// Console Looper - REAPER extension entry point, action registration, timer.
#ifndef WDL_NO_DEFINE_MINMAX
#define WDL_NO_DEFINE_MINMAX
#endif
#ifdef _WIN32
#include <windows.h>
#else
#include "WDL/swell/swell.h"
#endif

#define REAPERAPI_IMPLEMENT
#include "cl.h"

#include <cstdio>
#include <cstring>

HINSTANCE g_hInst = nullptr;

namespace cl {
int g_cmd_toggle = 0;
}

namespace {

using namespace cl;

enum Kind { kToggleWindow = 0, kMidiInput = -1 };  // anything > 0 is a button id

struct ActionDef {
  const char* ident;  // stable command name (never change after release)
  const char* desc;
  int kind;
  int cmd;
  gaccel_register_t accel;
};

// clang-format off
ActionDef g_actions[] = {
  {"CONSOLELOOPER_TOGGLE_WINDOW", "Console Looper: Show/hide window", kToggleWindow, 0, {}},
  {"CONSOLELOOPER_MIDI_INPUT",    "Console Looper: MIDI/OSC input (value selects learned mapping)", kMidiInput, 0, {}},
  {"CONSOLELOOPER_BTN_01", "Console Looper: Add track (+)", 1, 0, {}},
  {"CONSOLELOOPER_BTN_02", "Console Looper: Grab clip from selected track", 2, 0, {}},
  {"CONSOLELOOPER_BTN_03", "Console Looper: Launch 4 visible cells", 3, 0, {}},
  {"CONSOLELOOPER_BTN_04", "Console Looper: Up (previous track)", 4, 0, {}},
  {"CONSOLELOOPER_BTN_05", "Console Looper: Delete last track (-)", 5, 0, {}},
  {"CONSOLELOOPER_BTN_06", "Console Looper: Clear selected cell", 6, 0, {}},
  {"CONSOLELOOPER_BTN_07", "Console Looper: Record / stop (bar-quantised)", 7, 0, {}},
  {"CONSOLELOOPER_BTN_08", "Console Looper: Down (next track)", 8, 0, {}},
  {"CONSOLELOOPER_BTN_09", "Console Looper: Go to start", 9, 0, {}},
  {"CONSOLELOOPER_BTN_10", "Console Looper: Stop (next bar; press again = now)", 10, 0, {}},
  {"CONSOLELOOPER_BTN_11", "Console Looper: Play", 11, 0, {}},
  {"CONSOLELOOPER_BTN_12", "Console Looper: Go to end", 12, 0, {}},
  {"CONSOLELOOPER_LAUNCH_1", "Console Looper: Launch cell 1", 13, 0, {}},
  {"CONSOLELOOPER_LAUNCH_2", "Console Looper: Launch cell 2", 14, 0, {}},
  {"CONSOLELOOPER_LAUNCH_3", "Console Looper: Launch cell 3", 15, 0, {}},
  {"CONSOLELOOPER_LAUNCH_4", "Console Looper: Launch cell 4", 16, 0, {}},
  {"CONSOLELOOPER_STOP_1", "Console Looper: Stop cell 1", 17, 0, {}},
  {"CONSOLELOOPER_STOP_2", "Console Looper: Stop cell 2", 18, 0, {}},
  {"CONSOLELOOPER_STOP_3", "Console Looper: Stop cell 3", 19, 0, {}},
  {"CONSOLELOOPER_STOP_4", "Console Looper: Stop cell 4", 20, 0, {}},
  {"CONSOLELOOPER_SCROLL_UP",   "Console Looper: Scroll cells up", 21, 0, {}},
  {"CONSOLELOOPER_SCROLL_DOWN", "Console Looper: Scroll cells down", 22, 0, {}},
  {"CONSOLELOOPER_UNDO_REC",    "Console Looper: Undo last recording", 23, 0, {}},
  {"CONSOLELOOPER_QUANTIZE",    "Console Looper: Cycle launch/stop quantize", 24, 0, {}},
  {"CONSOLELOOPER_FADE_LAUNCH", "Console Looper: Toggle fade-in on launch", 25, 0, {}},
  {"CONSOLELOOPER_FADE_STOP",   "Console Looper: Toggle fade-out on stop", 26, 0, {}},
  {"CONSOLELOOPER_AUTOWARP",    "Console Looper: Toggle auto-warp to project tempo", 27, 0, {}},
  {"CONSOLELOOPER_STOP_ALL",    "Console Looper: Stop all clips (transport keeps running)", 28, 0, {}},
};
// clang-format on

bool OnCommand2(KbdSectionInfo*, int command, int val, int valhw, int relmode, HWND) {
  for (const ActionDef& a : g_actions) {
    if (a.cmd == 0 || a.cmd != command) continue;
    if (a.kind == kToggleWindow) {
      UI_Toggle();
    } else if (a.kind == kMidiInput) {
      Engine_HandleMidiValue(val);
      UI_Redraw();
    } else if (S.active) {
      // MIDI note-off / CC 0 arrives as val 0, val2 -1 (keyboard shortcuts don't): lets Gate and
      // Repeat launch modes see the release.
      const bool midi_release = (val == 0 && valhw == -1 && relmode == 0);
      if (a.kind >= 13 && a.kind <= 16 && midi_release) Engine_DoActionRelease(a.kind);
      else Engine_DoAction(a.kind);
      UI_Redraw();
    }
    return true;
  }
  return false;
}

int OnToggleAction(int command_id) {
  if (command_id == g_cmd_toggle) return UI_IsOpen() ? 1 : 0;
  return -1;
}


// Puts "Console Looper" in REAPER's Extensions menu (created via AddExtensionsMainMenu).
void OnCustomMenu(const char* menuidstr, void* menu, int flag) {
  if (!menuidstr || strcmp(menuidstr, "Main extensions") != 0 || !menu || !g_cmd_toggle) return;
  HMENU hm = (HMENU)menu;
  if (flag == 0) {
    static char label[] = "Console Looper";
    MENUITEMINFO mi = {0};
    mi.cbSize = sizeof(mi);
    mi.fMask = MIIM_TYPE | MIIM_ID;
    mi.fType = MFT_STRING;
    mi.wID = g_cmd_toggle;
    mi.dwTypeData = label;
    InsertMenuItem(hm, GetMenuItemCount(hm), TRUE, &mi);
  } else if (flag == 1) {
    CheckMenuItem(hm, g_cmd_toggle, MF_BYCOMMAND | (UI_IsOpen() ? MF_CHECKED : MF_UNCHECKED));
  }
}

void OnTimer() {
  Engine_Tick();
  if (UI_IsOpen()) UI_Redraw();
}

}  // namespace

extern "C" REAPER_PLUGIN_DLL_EXPORT int REAPER_PLUGIN_ENTRYPOINT(REAPER_PLUGIN_HINSTANCE hInstance,
                                                                 reaper_plugin_info_t* rec) {
  g_hInst = (HINSTANCE)hInstance;

  if (!rec) {  // REAPER is unloading us
    UI_Close();
    return 0;
  }
  if (rec->caller_version != REAPER_PLUGIN_VERSION || !rec->GetFunc) return 0;
  if (REAPERAPI_LoadAPI(rec->GetFunc) != 0) return 0;

  for (ActionDef& a : g_actions) {
    a.cmd = rec->Register("command_id", (void*)a.ident);
    if (!a.cmd) continue;
    a.accel.accel.fVirt = 0;
    a.accel.accel.key = 0;
    a.accel.accel.cmd = (unsigned short)a.cmd;
    a.accel.desc = a.desc;
    rec->Register("gaccel", &a.accel);
    if (a.kind == kToggleWindow) g_cmd_toggle = a.cmd;
  }

  Engine_SetMidiRecentApi((MidiRecentFn)rec->GetFunc("MIDI_GetRecentInputEvent"));  // optional (REAPER 6.20+)
  rec->Register("hookcommand2", (void*)OnCommand2);
  rec->Register("toggleaction", (void*)OnToggleAction);
  AddExtensionsMainMenu();
  rec->Register("hookcustommenu", (void*)OnCustomMenu);
  rec->Register("timer", (void*)OnTimer);
  return 1;
}
