// Renders the docked UI through a fake SWELL drawing layer and dumps the primitives as JSON
// (tests/render.py turns them into a PNG preview). Layout/visual check only - not REAPER.
#ifndef WDL_NO_DEFINE_MINMAX
#define WDL_NO_DEFINE_MINMAX
#endif
#define REAPERAPI_IMPLEMENT
#include "cl.h"
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

extern HINSTANCE g_hInst;
HINSTANCE g_hInst = nullptr;
namespace cl { int g_cmd_toggle = 0; }

struct Obj { int kind; int a, b, c; };           // 1 brush(color) 2 pen(color,width) 3 font(height,weight)
static std::vector<std::string> g_out;
static int g_pen_col = 0, g_pen_w = 1, g_brush = 0, g_txt = 0, g_font_h = 11, g_font_w = 400;
static int g_lx = 0, g_ly = 0;
static int g_cw = 1365, g_ch = 325;
static INT_PTR (*g_proc)(HWND, UINT, WPARAM, LPARAM) = nullptr;
static std::string esc(const char* s){ std::string o; for(;*s;++s){ if(*s=='"'||*s=='\\') o+='\\'; o+=*s; } return o; }
static void emit(const char* s){ g_out.push_back(s); }

struct SWELL_DialogResourceIndex* SWELL_curmodule_dialogresource_head = nullptr;
HWND SWELL_CreateDialog(struct SWELL_DialogResourceIndex*, const char*, HWND, DLGPROC p, LPARAM){ g_proc=p; return (HWND)0x1; }
void SWELL_MakeSetCurParms(float,float,float,float,HWND,bool,bool){}
void SWELL_GenerateDialogFromList(const void*, int){}
HBRUSH CreateSolidBrush(int c){ Obj* o=new Obj{1,c,0,0}; return (HBRUSH)o; }
HPEN CreatePen(int, int w, int c){ Obj* o=new Obj{2,c,w,0}; return (HPEN)o; }
HFONT CreateFont(int h,int,int,int w,int,char,char,char,char,char,char,char,char,const char*){ Obj* o=new Obj{3,h,w,0}; return (HFONT)o; }
void DeleteObject(HGDIOBJ){}
HGDIOBJ SelectObject(HDC, HGDIOBJ o){ Obj* p=(Obj*)o; if(p){ if(p->kind==1) g_brush=p->a; else if(p->kind==2){ g_pen_col=p->a; g_pen_w=p->b; } else if(p->kind==3){ g_font_h=p->a; g_font_w=p->b; } } return o; }
void SetBkMode(HDC,int){}
void SetTextColor(HDC,int c){ g_txt=c; }
void FillRect(HDC, const RECT* r, HBRUSH b){ Obj* o=(Obj*)b; char t[160]; snprintf(t,sizeof(t),"{\"t\":\"r\",\"x0\":%d,\"y0\":%d,\"x1\":%d,\"y1\":%d,\"c\":%d}",(int)r->left,(int)r->top,(int)r->right,(int)r->bottom,o?o->a:0); emit(t); }
void Ellipse(HDC,int l,int t,int r,int b){ char s[200]; snprintf(s,sizeof(s),"{\"t\":\"e\",\"x0\":%d,\"y0\":%d,\"x1\":%d,\"y1\":%d,\"c\":%d}",l,t,r,b,g_brush); emit(s); }
void MoveToEx(HDC,int x,int y,POINT*){ g_lx=x; g_ly=y; }
void LineTo(HDC,int x,int y){ char s[200]; snprintf(s,sizeof(s),"{\"t\":\"l\",\"x0\":%d,\"y0\":%d,\"x1\":%d,\"y1\":%d,\"c\":%d,\"w\":%d}",g_lx,g_ly,x,y,g_pen_col,g_pen_w); emit(s); g_lx=x; g_ly=y; }
int DrawText(HDC,const char* b,int,RECT* r,int fl){ char s[400]; snprintf(s,sizeof(s),"{\"t\":\"s\",\"x0\":%d,\"y0\":%d,\"x1\":%d,\"y1\":%d,\"c\":%d,\"h\":%d,\"b\":%d,\"fl\":%d,\"s\":\"%s\"}",(int)r->left,(int)r->top,(int)r->right,(int)r->bottom,g_txt,g_font_h,g_font_w>=600,fl,esc(b).c_str()); emit(s); return 0; }
HDC BeginPaint(HWND, PAINTSTRUCT*){ return (HDC)0x2; }
BOOL EndPaint(HWND, PAINTSTRUCT*){ return TRUE; }
void GetClientRect(HWND, RECT* r){ r->left=0; r->top=0; r->right=g_cw; r->bottom=g_ch; }
bool GetWindowRect(HWND, RECT* r){ r->left=100; r->top=100; r->right=100+g_cw; r->bottom=100+g_ch; return true; }
void SetWindowPos(HWND,HWND,int,int,int,int,int){}
void ShowWindow(HWND,int){}
void SetFocus(HWND){}
UINT_PTR SetTimer(HWND,UINT_PTR,UINT,TIMERPROC){ return 0; }
BOOL KillTimer(HWND,UINT_PTR){ return TRUE; }
__attribute__((weak)) WORD GetAsyncKeyState(int){ return 0; }
HWND SetCapture(HWND){ return nullptr; }
void ReleaseCapture(){}
BOOL InvalidateRect(HWND,const RECT*,int){ return TRUE; }
bool IsWindowVisible(HWND){ return true; }
void DestroyWindow(HWND){}
UINT DragQueryFile(HDROP,UINT,char*,UINT){ return 0; }
void DragFinish(HDROP){}
BOOL DragQueryPoint(HDROP,LPPOINT){ return FALSE; }
HMENU CreatePopupMenu(){ return (HMENU)0x3; }
void InsertMenuItem(HMENU,int,BOOL,MENUITEMINFO*){}
void ClientToScreen(HWND,POINT*){}
int TrackPopupMenu(HMENU,int,int,int,int,HWND,const RECT*){ return 0; }
void DestroyMenu(HMENU){}
BOOL PostMessage(HWND,UINT,WPARAM,LPARAM){ return TRUE; }

struct FTrack { GUID g; };
static int dock_idx=0;
static std::vector<FTrack*> g_tr; static FTrack* g_sel=nullptr;
int main(int argc,char** argv){
  const char* scenario = argc>1?argv[1]:"empty";
  if(argc>2) g_cw=atoi(argv[2]);
  if(argc>3) g_ch=atoi(argv[3]);
  if(argc>4) dock_idx=atoi(argv[4]);
  DockIsChildOfDock=[](HWND,bool*)->int{ return dock_idx; };
  for(int i=0;i<4;i++){ FTrack* t=new FTrack; memset(&t->g,0,sizeof(GUID)); t->g.Data1=0x1000+i; g_tr.push_back(t); }
  g_sel=g_tr[2];
  CountTracks=[](ReaProject*){ return 4; };
  GetTrack=[](ReaProject*,int i)->MediaTrack*{ return (i>=0&&i<4)?(MediaTrack*)g_tr[i]:nullptr; };
  GetTrackGUID=[](MediaTrack* t)->GUID*{ return &((FTrack*)t)->g; };
  guidToString=[](const GUID* g,char* d){ snprintf(d,64,"{%08X}",g->Data1); };
  GetSelectedTrack=[](ReaProject*,int)->MediaTrack*{ return (MediaTrack*)g_sel; };
  SetOnlyTrackSelected=[](MediaTrack* t){ g_sel=(FTrack*)t; };
  GetTrackColor=[](MediaTrack*){ return 0; };
  ColorFromNative=[](int,int* r,int* g,int* b){ *r=*g=*b=0; };
  GetPlayState=[](){ return 1; };
  GetPlayPosition=[](){ return 0.8; };
  EnumProjects=[](int,char*,int)->ReaProject*{ return (ReaProject*)1; };
  GetProjExtState=[](ReaProject*,const char*,const char*,char* b,int){ b[0]=0; return 0; };
  EnumProjExtState=[](ReaProject*,const char*,int,char*,int,char*,int){ return false; };
  time_precise=[](){ return 100.0; };
  GetSetMediaTrackInfo_String=[](MediaTrack* t,const char*,char* b,bool)->bool{ strcpy(b, t==(MediaTrack*)g_tr[0]?"Drums":""); return true; };
  GetMainHwnd=[]()->HWND{ return (HWND)0x9; };
  GetExtState=[](const char*,const char* k)->const char*{ return strcmp(k,"dockmode")==0?(dock_idx>=0?"1":"0"):""; };
  SetExtState=[](const char*,const char*,const char*,bool){};
  DockWindowAddEx=[](HWND,const char*,const char*,bool){};
  DockWindowActivate=[](HWND){};
  DockWindowRemove=[](HWND){};
  RefreshToolbar2=[](int,int){};
  ShowConsoleMsg=[](const char*){};
  SetProjExtState=[](ReaProject*,const char*,const char*,const char*){ return 0; };
  using namespace cl;
  UI_Open();
  const std::string gA=TrackGuid((MediaTrack*)g_tr[0]), gB=TrackGuid((MediaTrack*)g_tr[1]);
  Staged a; a.path="/x/a.wav"; a.name="SBH_Style15_122bpm_Amin7_STAB2_2bar.wav"; a.last_end=3.0; a.item_len=2.0; S.staged[gA]=a;
  Staged b; b.path="/x/b.wav"; b.name="SBH_Style15_122bpm_G6-C_STAB1_2bar.wav"; S.staged[gB]=b;
  if(strcmp(scenario,"clip")==0){
    g_sel=g_tr[0];
    S.staged[gA].cs.mode=LM_GATE; S.staged[gA].cs.legato=true; S.staged[gA].cs.quant=2; S.staged[gA].cs.warp=1;
    S.staged[gA].cs.fa_a=FA_NEXT; S.staged[gA].cs.fa_b=FA_STOP; S.staged[gA].cs.fa_chance=70; S.staged[gA].cs.fa_bars=4;
    S.staged[gA].cs.gain_db=-6.0; S.staged[gA].cs.transpose=3;
    S.auto_warp=true;
  }
  GetMediaTrackInfo_Value=[](MediaTrack*,const char* k)->double{ return strcmp(k,"D_VOL")==0?1.0:0.0; };
  if(g_proc){
    g_proc((HWND)1,WM_INITDIALOG,0,0); g_proc((HWND)1,WM_PAINT,0,0);
    auto click=[](int x,int y){ g_proc((HWND)1,WM_LBUTTONDOWN,0,MAKELPARAM(x,y)); g_proc((HWND)1,WM_LBUTTONUP,0,MAKELPARAM(x,y)); g_proc((HWND)1,WM_PAINT,0,0); };
    if(!strcmp(scenario,"mixer")) click(50,379);
    if(!strcmp(scenario,"global")) click(217,379);
    if(!strcmp(scenario,"clip")) click(300,379);
    if(!strcmp(scenario,"menu")) click(50,17);
    if(!strcmp(scenario,"learn")){ click(50,17); click(50,94); }
    g_out.clear(); g_proc((HWND)1,WM_PAINT,0,0);
  }
  printf("{\"w\":%d,\"h\":%d,\"ops\":[\n",g_cw,g_ch);
  for(size_t i=0;i<g_out.size();++i) printf("%s%s\n",g_out[i].c_str(),i+1<g_out.size()?",":"");
  printf("]}\n");
  return 0;
}
