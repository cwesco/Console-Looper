// Logic test for engine.cpp against a mock REAPER (120 BPM, 4/4 => 1 bar = 2.0 s).
// Not a substitute for testing inside REAPER; it checks the timing/state logic.
#ifndef WDL_NO_DEFINE_MINMAX
#define WDL_NO_DEFINE_MINMAX
#endif
#define REAPERAPI_IMPLEMENT
#include "cl.h"
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

struct MTrack; 
struct Src { std::string path; };
struct MItem { double pos=0,len=0,startoffs=0,fin=0,fout=0,rate=1,vol=1,pitch=0; bool midi=false; std::string chunk; bool sel=false,loop=false; Src src; MTrack* tr=nullptr; };
struct MTrack { GUID g; std::string name; std::vector<MItem*> items; bool arm=false; };

static std::vector<MTrack*> g_tracks;
static MTrack* g_seltrack = nullptr;
static double g_bar = 2.0, g_insert_len = 4.0, g_src_len = 10.0; static bool g_rec_midi = false;
#include <map>
static std::map<std::string,std::string> g_ext;
static double g_now = 100.0, g_cursor = 0, g_play_pos = 0;
static int g_state = 0;
static double g_rec_start = 0; static MTrack* g_rec_track = nullptr;
static int g_fail = 0;
static const double kAhead = 0.02;  // render head ahead of audible

#define CHECK(c, ...) do { if(!(c)) { g_fail++; printf("  FAIL: " #c " "); printf(__VA_ARGS__); printf("\n"); } else printf("  ok: " #c "\n"); } while(0)
#define NEAR(a,b) (std::fabs((a)-(b))<1e-6)

static MItem* I(MediaItem* p){ return (MItem*)p; }
static MTrack* T(MediaTrack* p){ return (MTrack*)p; }

static void finalize_record() {
  if (!g_rec_track) return;
  MItem* it = new MItem; it->pos = g_rec_start; it->len = g_play_pos - g_rec_start; it->src.path = g_rec_midi? "" : "rec.wav"; it->midi = g_rec_midi; it->sel = true; it->tr = g_rec_track;
  for (auto* o : g_rec_track->items) o->sel = false;
  g_rec_track->items.push_back(it); g_rec_track = nullptr;
}

int main() {
  // ---- mock API ----
  AddMediaItemToTrack = [](MediaTrack* t)->MediaItem*{ MItem* it=new MItem; it->tr=T(t); T(t)->items.push_back(it); return (MediaItem*)it; };
  AddTakeToMediaItem = [](MediaItem* i)->MediaItem_Take*{ return (MediaItem_Take*)i; };
  PCM_Source_CreateFromFile = [](const char* f)->PCM_source*{ Src* s=new Src; s->path=f; return (PCM_source*)s; };
  GetSetMediaItemTakeInfo = [](MediaItem_Take* k, const char* p, void* v)->void*{ if(!strcmp(p,"P_SOURCE")) ((MItem*)k)->src = *(Src*)v; return nullptr; };
  GetSetMediaItemTakeInfo_String = [](MediaItem_Take*, const char*, char*, bool){ return true; };
  UpdateItemInProject = [](MediaItem*){};
  TimeMap2_timeToQN = [](ReaProject*, double t){ return t/g_bar*4.0; };
  TimeMap2_QNToTime = [](ReaProject*, double q){ return q/4.0*g_bar; };
  GetMediaSourceLength = [](PCM_source*, bool* qn){ if(qn)*qn=false; return g_src_len; };
  PCM_Source_Destroy = [](PCM_source*){};
  MIDI_SetItemExtents = [](MediaItem* i, double a, double b){ MItem* m=I(i); m->pos=a/4.0*g_bar; m->len=(b-a)/4.0*g_bar; return true; };
  GetMediaItem_Track = [](MediaItem* i)->MediaTrack*{ return (MediaTrack*)I(i)->tr; };
  GetSelectedMediaItem = [](ReaProject*, int)->MediaItem*{ for(auto* t:g_tracks) for(auto* i:t->items) if(i->sel) return (MediaItem*)i; return nullptr; };
  TakeIsMIDI = [](MediaItem_Take* k){ return ((MItem*)k)->midi; };
  GetItemStateChunk = [](MediaItem* i, char* b, int n, bool){ MItem* m=I(i); std::string c = m->chunk.empty()? "<ITEM\n  IGUID {A}\n  SEL 1\n  <TAKE\n    GUID {B}\n    <SOURCE MIDI\n      E 0 90 3c 60\n    >\n  >\n>\n" : m->chunk; snprintf(b,n,"%s",c.c_str()); return true; };
  SetItemStateChunk = [](MediaItem* i, const char* s, bool){ MItem* m=I(i); m->chunk=s; m->midi=true; m->src.path="midi-chunk"; return true; };
  ColorFromNative = [](int, int* r, int* g, int* b){ *r=*g=*b=0; };
  CountTrackMediaItems = [](MediaTrack* t){ return (int)T(t)->items.size(); };
  CountTracks = [](ReaProject*){ return (int)g_tracks.size(); };
  DeleteTrack = [](MediaTrack*){};
  DeleteTrackMediaItem = [](MediaTrack* t, MediaItem* i){ auto& v=T(t)->items; for(size_t k=0;k<v.size();k++) if(v[k]==I(i)){v.erase(v.begin()+k);return true;} return false; };
  EnumProjExtState = [](ReaProject*, const char*, int i, char* k, int kn, char* v, int vn){ if(i<0||i>=(int)g_ext.size()) return false; auto it=g_ext.begin(); std::advance(it,i); snprintf(k,kn,"%s",it->first.c_str()); snprintf(v,vn,"%s",it->second.c_str()); return true; };
  EnumProjects = [](int, char*, int)->ReaProject*{ return (ReaProject*)0x1; };
  GetActiveTake = [](MediaItem* i)->MediaItem_Take*{ return (MediaItem_Take*)i; };
  GetCursorPosition = [](){ return g_cursor; };
  GetMediaItemInfo_Value = [](MediaItem* i, const char* k){ MItem* m=I(i); if(!strcmp(k,"D_POSITION"))return m->pos; if(!strcmp(k,"D_LENGTH"))return m->len; if(!strcmp(k,"D_FADEINLEN"))return m->fin; if(!strcmp(k,"D_FADEOUTLEN"))return m->fout; if(!strcmp(k,"D_VOL"))return m->vol; return 0.0; };
  GetMediaItemTakeInfo_Value = [](MediaItem_Take* t, const char* k){ MItem* m=(MItem*)t; if(!strcmp(k,"D_STARTOFFS"))return m->startoffs; if(!strcmp(k,"D_PLAYRATE"))return m->rate; return 0.0; };
  GetMediaItemTake_Source = [](MediaItem_Take* t)->PCM_source*{ return (PCM_source*)&((MItem*)t)->src; };
  GetMediaSourceFileName = [](PCM_source* s, char* b, int n){ snprintf(b,n,"%s",((Src*)s)->path.c_str()); };
  GetMediaTrackInfo_Value = [](MediaTrack*, const char*){ return 0.0; };
  GetToggleCommandState = [](int){ return 0; };
  GetPlayPosition = [](){ return g_play_pos; };
  GetPlayPosition2 = [](){ return g_play_pos + kAhead; };
  GetPlayState = [](){ return g_state; };
  GetProjExtState = [](ReaProject*, const char*, const char* k, char* b, int n){ auto it=g_ext.find(k); if(it==g_ext.end()){ b[0]=0; return 0;} snprintf(b,n,"%s",it->second.c_str()); return (int)it->second.size(); };
  GetSelectedTrack = [](ReaProject*, int)->MediaTrack*{ return (MediaTrack*)g_seltrack; };
  GetSetMediaTrackInfo_String = [](MediaTrack* t, const char* k, char* s, bool set){ if(!strcmp(k,"P_NAME")){ if(set) T(t)->name=s; else snprintf(s,64,"%s",T(t)->name.c_str()); } return true; };
  GetTakeName = [](MediaItem_Take*)->const char*{ return "take"; };
  GetTrack = [](ReaProject*, int i)->MediaTrack*{ return (i>=0&&i<(int)g_tracks.size())?(MediaTrack*)g_tracks[i]:nullptr; };
  GetTrackGUID = [](MediaTrack* t)->GUID*{ return &T(t)->g; };
  GetTrackMediaItem = [](MediaTrack* t, int i)->MediaItem*{ return (MediaItem*)T(t)->items[i]; };
  GetTrackName = [](MediaTrack* t, char* b, int n){ snprintf(b,n,"%s",T(t)->name.c_str()); return true; };
  GetUserFileNameForRead = [](char*, const char*, const char*){ return false; };
  InsertMedia = [](const char* f, int)->int{ MItem* it=new MItem; it->pos=g_cursor; it->len=g_insert_len; it->src.path=f; it->tr=g_seltrack; g_seltrack->items.push_back(it); return 1; };
  InsertTrackAtIndex = [](int, bool){};
  Main_OnCommand = [](int c, int){
    if (c==1007){ g_state=1; g_play_pos=g_cursor; }
    else if (c==1016){ if(g_state&4) finalize_record(); g_state=0; }
    else if (c==1013){ if(g_state&4){ finalize_record(); g_state &= ~4; } else { if(!(g_state&1)){ g_state=5; g_play_pos=g_cursor; g_rec_start=g_cursor; } else { g_state|=4; g_rec_start=g_play_pos; } g_rec_track=g_seltrack; } }
    else if (c==41385){ for(auto* t:g_tracks) for(auto* i:t->items) if(i->sel) i->src.path="glued.wav"; }
  };
  SetEditCurPos = [](double t, bool, bool){ g_cursor=t; };
  SetMediaItemInfo_Value = [](MediaItem* i, const char* k, double v){ MItem* m=I(i); if(!strcmp(k,"D_POSITION"))m->pos=v; else if(!strcmp(k,"D_LENGTH"))m->len=v; else if(!strcmp(k,"B_LOOPSRC"))m->loop=v!=0; else if(!strcmp(k,"D_FADEINLEN"))m->fin=v; else if(!strcmp(k,"D_FADEOUTLEN"))m->fout=v; else if(!strcmp(k,"D_VOL"))m->vol=v; return true; };
  SetMediaItemTakeInfo_Value = [](MediaItem_Take* t, const char* k, double v){ if(!strcmp(k,"D_STARTOFFS")) ((MItem*)t)->startoffs=v; else if(!strcmp(k,"D_PLAYRATE")) ((MItem*)t)->rate=v; else if(!strcmp(k,"D_PITCH")) ((MItem*)t)->pitch=v; return true; };
  SetMediaTrackInfo_Value = [](MediaTrack* t, const char* k, double v){ if(!strcmp(k,"I_RECARM")) T(t)->arm=v!=0; return true; };
  SetOnlyTrackSelected = [](MediaTrack* t){ g_seltrack=T(t); };
  SetProjExtState = [](ReaProject*, const char*, const char* k, const char* v){ g_ext[k]=v; return 0; };
  ShowConsoleMsg = [](const char* m){ printf("  [console] %s", m); };
  TimeMap2_timeToBeats = [](ReaProject*, double t, int* m, int*, double*, int*){ int mm=(int)std::floor(t/g_bar); if(m)*m=mm; return (t-mm*g_bar)/g_bar*4.0; };
  TimeMap_GetMeasureInfo = [](ReaProject*, int m, double*, double*, int*, int*, double*){ return m*g_bar; };
  TrackList_AdjustWindows = [](bool){};
  Undo_BeginBlock = [](){}; Undo_EndBlock = [](const char*, int){}; UpdateArrange = [](){};
  ValidatePtr = [](void*, const char*){ return true; };
  ValidatePtr2 = [](ReaProject*, void*, const char*){ return true; };
  guidToString = [](const GUID* g, char* d){ snprintf(d,64,"{%08X}",g->Data1); };
  time_precise = [](){ return g_now; };

  for (int i=0;i<4;i++){ MTrack* t=new MTrack; memset(&t->g,0,sizeof(GUID)); t->g.Data1=0x1000+i; t->name="Track "+std::to_string(i+1); g_tracks.push_back(t); }
  using namespace cl;
  cl::Engine_Open();
  const std::string g0 = TrackGuid((MediaTrack*)g_tracks[0]);
  Staged st; st.path="clip.wav"; st.name="clip"; S.staged[g0]=st;

  printf("T1: launch while playing, audible 1.00 (render 1.02) -> bar line at 2.0\n");
  g_state=1; g_play_pos=1.0; S.prev_play_state=1;
  LaunchClip((MediaTrack*)g_tracks[0], g0);
  { MItem* it=g_tracks[0]->items.back();
    CHECK(NEAR(it->pos,2.0),"pos=%f",it->pos); CHECK(it->loop,""); CHECK(NEAR(it->len,40.0),"len=%f",it->len);
    CHECK(NEAR(*S.staged[g0].last_end,6.0),"last_end=%f",*S.staged[g0].last_end); }

  printf("T1b: fresh launch at audible 1.95 (inside 50 ms lead of bar line 2.0) -> rolls to 4.0\n");
  S.staged[g0]=st; for(auto* i:g_tracks[0]->items) delete i; g_tracks[0]->items.clear();
  g_play_pos=1.95; LaunchClip((MediaTrack*)g_tracks[0], g0);
  CHECK(NEAR(g_tracks[0]->items.back()->pos,4.0),"pos=%f",g_tracks[0]->items.back()->pos);

  printf("T2: bar-quantised transport stop; items trimmed at press, stop fires after the bar line\n");
  for(auto* i:g_tracks[0]->items) delete i; g_tracks[0]->items.clear();
  S.staged[g0]=st; g_play_pos=1.0; LaunchClip((MediaTrack*)g_tracks[0], g0);   // item at 2.0
  g_state=1; g_play_pos=2.5; S.prev_play_state=1; g_now+=0.1;
  Engine_DoAction(10);
  MItem* it = g_tracks[0]->items.back();
  CHECK(NEAR(it->len,2.0),"trimmed at press: len=%f (end %f)",it->len,it->pos+it->len);
  g_play_pos=3.99; Engine_Tick(); CHECK(g_state==1,"still playing before the bar line");
  g_play_pos=4.012; Engine_Tick(); CHECK(g_state==0,"Stop issued once audible >= 4.0");
  Engine_Tick();
  CHECK(NEAR(it->len,2.0),"item NOT pushed a bar further: len=%f",it->len);
  CHECK(NEAR(g_cursor,4.0),"cursor on the bar line: %f",g_cursor);
  CHECK(S.staged[g0].stopped,"cell marked stopped");

  printf("T2b: Stop pressed with a clip queued for the stop bar -> queued item removed at once\n");
  for(auto* i:g_tracks[0]->items) delete i; g_tracks[0]->items.clear();
  S.staged[g0]=st; g_state=1; g_play_pos=1.0; S.prev_play_state=1; LaunchClip((MediaTrack*)g_tracks[0], g0); // item at 2.0
  Engine_DoAction(10);
  CHECK(g_tracks[0]->items.empty(),"queued item deleted (items=%zu)",g_tracks[0]->items.size());

  printf("T4: RAPID launch then cell Stop (item still ahead of the playhead) -> deleted, not orphaned\n");
  for(auto* i:g_tracks[0]->items) delete i; g_tracks[0]->items.clear();
  S.staged[g0]=st; S.pending_transport_stop.reset(); g_state=1; g_play_pos=1.0; S.prev_play_state=1;
  LaunchClip((MediaTrack*)g_tracks[0], g0);
  CHECK(g_tracks[0]->items.size()==1 && NEAR(g_tracks[0]->items[0]->pos,2.0),"queued at 2.0");
  StopCell((MediaTrack*)g_tracks[0], g0);
  CHECK(g_tracks[0]->items.empty(),"item removed (items=%zu)",g_tracks[0]->items.size());
  CHECK(S.staged[g0].stopped && !S.staged[g0].last_end,"cell state reset");

  printf("T4b: launch while playing, then transport stops before the bar -> queued item deleted\n");
  S.staged[g0]=st; g_state=1; g_play_pos=1.0; S.prev_play_state=1;
  LaunchClip((MediaTrack*)g_tracks[0], g0);
  g_state=0; g_play_pos=1.3; Engine_Tick();
  CHECK(g_tracks[0]->items.empty(),"item removed on transport stop (items=%zu)",g_tracks[0]->items.size());

  printf("T4c: playing clip + Stop cell mid-bar -> trimmed to bar end, kept\n");
  S.staged[g0]=st; g_state=1; g_play_pos=1.0; S.prev_play_state=1; LaunchClip((MediaTrack*)g_tracks[0], g0); // at 2.0
  g_play_pos=2.7; StopCell((MediaTrack*)g_tracks[0], g0);
  CHECK(g_tracks[0]->items.size()==1 && NEAR(g_tracks[0]->items[0]->len,2.0),"len=%f",g_tracks[0]->items.empty()?-1:g_tracks[0]->items[0]->len);

  printf("T5: slider length 2 bars; Rec from stopped (cursor 0.3) -> start bar 2.0, end 6.0\n");
  for(auto* i:g_tracks[0]->items) delete i; g_tracks[0]->items.clear(); S.staged.clear();
  g_state=0; g_cursor=0.3; g_seltrack=g_tracks[0]; S.prev_play_state=0; S.record_bar_length=2;
  Engine_DoAction(7);
  CHECK(S.is_recording_active && NEAR(S.recording_session->start_time,2.0) && NEAR(S.recording_session->end_time,6.0),"start=%f end=%f",S.recording_session->start_time,S.recording_session->end_time);
  CHECK(NEAR(g_play_pos,1.9)&&g_state==1,"transport started 100 ms before the bar line (pos=%f)",g_play_pos);
  Engine_Tick(); CHECK((g_state&4)!=0,"recording running before the bar line");
  g_play_pos=6.01; Engine_Tick(); CHECK((g_state&4)!=0,"inside stop guard: still recording");
  g_play_pos=6.04; Engine_Tick();
  { MItem* r=g_tracks[0]->items.front();
    CHECK(NEAR(r->pos,2.0),"item snapped to bar line: pos=%f",r->pos);
    CHECK(NEAR(r->startoffs,0.1),"take offset trims pre-roll: %f",r->startoffs);
    CHECK(!r->loop && NEAR(r->len,4.0),"item is exactly 2 bars, no source looping (len=%f)",r->len);
    CHECK(g_tracks[0]->items.size()==11,"11 back-to-back repetitions (%zu)",g_tracks[0]->items.size());
    bool ok=true; for(size_t k=0;k<g_tracks[0]->items.size();k++){ MItem* q=g_tracks[0]->items[k]; if(!NEAR(q->pos,2.0+4.0*k)||!NEAR(q->len,4.0)||!NEAR(q->startoffs,0.1)||q->src.path!="rec.wav") ok=false; }
    CHECK(ok,"every repetition starts/ends on the bar grid with the same trim");
    CHECK(S.staged.count(g0)&&NEAR(*S.staged[g0].item_len,4.0)&&NEAR(*S.staged[g0].loop_len,4.0)&&NEAR(*S.staged[g0].src_offset,0.1),"cell remembers loop length + offset");
    CHECK(!S.is_recording_active,"session closed"); }

  printf("T5b: Undo last recording removes every repetition and the cell\n");
  Engine_DoAction(23);
  CHECK(g_tracks[0]->items.empty() && !S.staged.count(g0),"items=%zu cell cleared",g_tracks[0]->items.size());

  printf("T6: Rec while playing (audible 3.5), manual stop quantises to next bar\n");
  for(auto* i:g_tracks[0]->items) delete i; g_tracks[0]->items.clear(); S.staged.clear();
  g_state=1; g_play_pos=3.5; S.prev_play_state=1; g_seltrack=g_tracks[0]; S.record_bar_length=4;
  Engine_DoAction(7);
  CHECK(NEAR(S.recording_session->start_time,4.0)&&NEAR(S.recording_session->end_time,12.0),"start 4.0 end 12.0");
  g_play_pos=3.85; Engine_Tick(); CHECK(!(g_state&4),"not yet");
  g_play_pos=3.91; Engine_Tick(); CHECK((g_state&4)!=0,"recording started 90 ms early");
  g_play_pos=5.0; Engine_DoAction(7);
  CHECK(S.recording_session->manual_stop && NEAR(S.recording_session->end_time,6.0),"stop quantised to 6.0 (end=%f)",S.recording_session->end_time);
  g_play_pos=6.04; Engine_Tick();
  { MItem* r=g_tracks[0]->items.front();
    CHECK(NEAR(r->pos,4.0)&&NEAR(r->startoffs,0.09)&&NEAR(r->len,2.0),"pos=%f offs=%f len=%f",r->pos,r->startoffs,r->len);
    CHECK(S.staged[g0].item_len && NEAR(*S.staged[g0].item_len,2.0),"1-bar loop"); }

  printf("T6b: recorded cell: loop keeps extending, and a relaunch is exact (offset + length, not the raw file)\n");
  { size_t before=g_tracks[0]->items.size();
    S.staged[g0].native_end = 4.0+2.0*5;   // pretend the playhead is close to the end of the repeats
    g_play_pos=4.0+2.0*5-1.0; g_state=1; S.prev_play_state=1; Engine_Tick();
    CHECK(g_tracks[0]->items.size()==before+10,"10 more repetitions appended (%zu -> %zu)",before,g_tracks[0]->items.size());
    StopCell((MediaTrack*)g_tracks[0], g0);
    for(auto* i:g_tracks[0]->items) delete i; g_tracks[0]->items.clear();
    g_play_pos=1.0; g_cursor=0; g_state=1; S.prev_play_state=1;
    LaunchClip((MediaTrack*)g_tracks[0], g0);
    MItem* q=g_tracks[0]->items.front();
    CHECK(g_tracks[0]->items.size()==10 && NEAR(q->pos,2.0)&&NEAR(q->len,2.0)&&NEAR(q->startoffs,0.09),"relaunch: %zu items, pos=%f len=%f offs=%f",g_tracks[0]->items.size(),q->pos,q->len,q->startoffs); }

  printf("T8: relaunch a PLAYING clip mid-playback: old pass cut at next half bar (with fade-out), new pass starts there (fade-in)\n");
  for(auto* i:g_tracks[0]->items) delete i; g_tracks[0]->items.clear();
  S.staged[g0]=st; g_state=1; g_play_pos=1.0; S.prev_play_state=1; S.fade_on_launch=true; S.fade_on_stop=true; S.fade_in_ms=10; S.fade_out_ms=10;
  LaunchClip((MediaTrack*)g_tracks[0], g0);           // first pass at 2.0
  g_play_pos=2.5; LaunchClip((MediaTrack*)g_tracks[0], g0);   // click again while playing
  CHECK(g_tracks[0]->items.size()==2,"2 items (%zu)",g_tracks[0]->items.size());
  { MItem* a=g_tracks[0]->items[0]; MItem* b=g_tracks[0]->items[1];
    CHECK(NEAR(a->pos,2.0)&&NEAR(a->len,1.0),"old pass cut at 3.0: len=%f",a->len);
    CHECK(NEAR(a->fout,0.010),"old pass fades out: %f",a->fout);
    CHECK(NEAR(b->pos,3.0)&&NEAR(b->fin,0.010),"new pass at 3.0 with fade-in: pos=%f fin=%f",b->pos,b->fin);
    CHECK(S.staged[g0].last_end && !S.staged[g0].stopped,"cell playing"); }

  printf("T9: fades disabled -> no fades written\n");
  for(auto* i:g_tracks[0]->items) delete i; g_tracks[0]->items.clear();
  S.staged[g0]=st; S.fade_on_launch=false; S.fade_on_stop=false; g_play_pos=1.0;
  LaunchClip((MediaTrack*)g_tracks[0], g0); g_play_pos=2.5; StopCell((MediaTrack*)g_tracks[0], g0);
  CHECK(NEAR(g_tracks[0]->items[0]->fin,0.0)&&NEAR(g_tracks[0]->items[0]->fout,0.0),"fin=%f fout=%f",g_tracks[0]->items[0]->fin,g_tracks[0]->items[0]->fout);
  S.fade_on_launch=true; S.fade_on_stop=true;

  printf("T10: musical grid: 1/4 note launch + stop, 2-bar launch\n");
  for(auto* i:g_tracks[0]->items) delete i; g_tracks[0]->items.clear();
  S.quant_index=2; /* 1/4 */ S.staged[g0]=st; g_play_pos=2.5; g_state=1; S.prev_play_state=1;
  LaunchClip((MediaTrack*)g_tracks[0], g0);
  CHECK(NEAR(g_tracks[0]->items.back()->pos,3.0),"1/4: launch lands on beat at 3.0 (pos=%f)",g_tracks[0]->items.back()->pos);
  g_play_pos=3.2; StopCell((MediaTrack*)g_tracks[0], g0);   // stop at next beat: 3.5
  CHECK(NEAR(g_tracks[0]->items.back()->pos+g_tracks[0]->items.back()->len,3.5),"1/4: stop ends on next beat 3.5 (end=%f)",g_tracks[0]->items.back()->pos+g_tracks[0]->items.back()->len);
  for(auto* i:g_tracks[0]->items) delete i; g_tracks[0]->items.clear();
  S.quant_index=5; /* 2 bars */ S.staged[g0]=st; g_play_pos=4.5;
  LaunchClip((MediaTrack*)g_tracks[0], g0);
  CHECK(NEAR(g_tracks[0]->items.back()->pos,8.0),"2 bars: launch at 8.0 (pos=%f)",g_tracks[0]->items.back()->pos);
  S.quant_index=4;

  printf("T11: Grab = the selected clip, exactly as trimmed, into the selected cell\n");
  { MItem* c=new MItem; c->pos=0;c->len=2.0;c->startoffs=0.5;c->src.path="clip2.wav";c->sel=true;c->tr=g_tracks[1]; g_tracks[1]->items.push_back(c);
    g_seltrack=g_tracks[0];
    Engine_DoAction(2);
    const std::string g1=TrackGuid((MediaTrack*)g_tracks[0]);   // goes to the selected track's cell
    CHECK(S.staged.count(g1)&&S.staged[g1].path=="clip2.wav"&&S.staged[g1].loop_len&&NEAR(*S.staged[g1].loop_len,2.0)&&NEAR(*S.staged[g1].src_offset,0.5),"trimmed clip kept exactly, imported into the selected cell");
    c->startoffs=0;c->len=10.0; S.staged.erase(g1); Engine_DoAction(2);
    CHECK(S.staged.count(g1)&&!S.staged[g1].loop_len,"untrimmed clip stored as plain file");
    c->sel=false; S.staged.erase(g1); Engine_DoAction(2);
    CHECK(!S.staged.count(g1),"nothing selected -> nothing grabbed"); }

  printf("W1: auto-warp: a 3.3 s loop at a 2 s bar is stretched onto 2 bars\n");
  S.auto_warp=true; S.quant_index=4;
  for(auto* i:g_tracks[0]->items) delete i; g_tracks[0]->items.clear();
  S.staged[g0]=st; g_insert_len=3.3; g_state=1; g_play_pos=1.0; S.prev_play_state=1;
  LaunchClip((MediaTrack*)g_tracks[0], g0);
  { MItem* a=g_tracks[0]->items.back();
    CHECK(NEAR(a->rate,3.3/4.0),"playrate=%f",a->rate);
    CHECK(NEAR(*S.staged[g0].item_len,4.0)&&NEAR(a->len,40.0)&&a->loop,"loop length 4.0 s (2 bars), source looped: len=%f",a->len);
    CHECK(S.staged[g0].warp_rate.has_value(),"warp flagged for the UI"); }

  printf("W2: tolerance: 4.003 s already fits (no stretch); 4.02 s gets a tiny stretch\n");
  for(auto* i:g_tracks[0]->items) delete i; g_tracks[0]->items.clear();
  S.staged[g0]=st; g_insert_len=4.003; LaunchClip((MediaTrack*)g_tracks[0], g0);
  CHECK(NEAR(g_tracks[0]->items.back()->rate,1.0),"4.003: rate=%f",g_tracks[0]->items.back()->rate);
  for(auto* i:g_tracks[0]->items) delete i; g_tracks[0]->items.clear();
  S.staged[g0]=st; g_insert_len=4.02; LaunchClip((MediaTrack*)g_tracks[0], g0);
  CHECK(NEAR(g_tracks[0]->items.back()->rate,4.02/4.0),"4.02: rate=%f",g_tracks[0]->items.back()->rate);

  printf("W3: a 0.4 s one-shot is not a loop -> never stretched; toggle off -> no warp\n");
  for(auto* i:g_tracks[0]->items) delete i; g_tracks[0]->items.clear();
  S.staged[g0]=st; g_insert_len=0.4; LaunchClip((MediaTrack*)g_tracks[0], g0);
  CHECK(NEAR(g_tracks[0]->items.back()->rate,1.0),"one-shot rate=%f",g_tracks[0]->items.back()->rate);
  for(auto* i:g_tracks[0]->items) delete i; g_tracks[0]->items.clear();
  S.auto_warp=false; S.staged[g0]=st; g_insert_len=3.3; LaunchClip((MediaTrack*)g_tracks[0], g0);
  CHECK(NEAR(g_tracks[0]->items.back()->rate,1.0)&&NEAR(*S.staged[g0].item_len,3.3),"warp off: rate=%f len=%f",g_tracks[0]->items.back()->rate,*S.staged[g0].item_len);
  S.auto_warp=true; g_insert_len=4.0;

  printf("W4: recorded loop (made at 120 BPM) relaunched after the project went to 100 BPM -> stretched to 2 bars of 2.4 s\n");
  for(auto* i:g_tracks[0]->items) delete i; g_tracks[0]->items.clear();
  { Staged rs; rs.path="rec.wav"; rs.name="rec"; rs.loop_len=4.0; rs.src_offset=0.1; S.staged[g0]=rs; }
  g_bar=2.4; g_state=1; g_play_pos=1.0; S.prev_play_state=1;
  LaunchClip((MediaTrack*)g_tracks[0], g0);
  { bool ok=g_tracks[0]->items.size()==10; for(size_t k=0;k<g_tracks[0]->items.size();k++){ MItem* q=g_tracks[0]->items[k]; if(!NEAR(q->pos,2.4+4.8*k)||!NEAR(q->len,4.8)||!NEAR(q->rate,4.0/4.8)||!NEAR(q->startoffs,0.1)) ok=false; }
    CHECK(ok,"10 repeats at 2.4 + 4.8k, len 4.8, rate %f, offset kept",4.0/4.8); }
  g_bar=2.0;

  printf("W5: Grab keeps the clip's own stretch; a 0.5x clip is not re-warped\n");
  { MItem* c=new MItem; c->pos=0;c->len=2.0;c->startoffs=0;c->rate=0.5;c->src.path="slow.wav";c->sel=true;c->tr=g_tracks[1]; g_tracks[1]->items.push_back(c);
    g_seltrack=g_tracks[1]; Engine_DoAction(2);
    const std::string g1=TrackGuid((MediaTrack*)g_tracks[1]);
    CHECK(S.staged[g1].playrate&&NEAR(*S.staged[g1].playrate,0.5)&&S.staged[g1].loop_len&&NEAR(*S.staged[g1].loop_len,2.0),"rate+length stored");
    for(auto* i:g_tracks[1]->items) delete i; g_tracks[1]->items.clear();
    g_seltrack=g_tracks[1]; g_state=1; g_play_pos=1.0; S.prev_play_state=1;
    LaunchClip((MediaTrack*)g_tracks[1], g1);
    MItem* q=g_tracks[1]->items.front();
    CHECK(NEAR(q->rate,0.5)&&NEAR(q->len,2.0),"relaunch keeps rate=%f len=%f",q->rate,q->len); }

  printf("M1: Grab a MIDI item from another track into the SELECTED cell (no drag and drop)\n");
  for(auto* i:g_tracks[0]->items) delete i; g_tracks[0]->items.clear(); S.staged.clear();
  { MItem* mi=new MItem; mi->pos=8.0; mi->len=4.0; mi->midi=true; mi->sel=true; mi->tr=g_tracks[2]; mi->src.path="inproject"; g_tracks[2]->items.push_back(mi);
    g_seltrack=g_tracks[0];
    Engine_DoAction(2);
    CHECK(S.staged.count(g0)&&!S.staged[g0].midi_chunk.empty()&&S.staged[g0].path=="(MIDI item)","MIDI item stored in the selected cell");
    CHECK(S.staged[g0].midi_len_qn&&NEAR(*S.staged[g0].midi_len_qn,8.0),"length kept in quarter notes: %f",S.staged[g0].midi_len_qn.value_or(-1));
    CHECK(S.staged[g0].midi_chunk.find("GUID")==std::string::npos&&S.staged[g0].midi_chunk.find("SEL 1")==std::string::npos,"item/take GUIDs and selection stripped");
    mi->sel=false; }

  printf("M2: MIDI cell that already fits the grid: no stretch, back-to-back items; tempo change only changes its length\n");
  g_state=1; g_play_pos=1.0; S.prev_play_state=1; g_insert_len=4.0;
  LaunchClip((MediaTrack*)g_tracks[0], g0);
  { bool ok=g_tracks[0]->items.size()==10; for(size_t k=0;k<g_tracks[0]->items.size();k++){ MItem* q=g_tracks[0]->items[k]; if(!NEAR(q->pos,2.0+4.0*k)||!NEAR(q->len,4.0)||!NEAR(q->rate,1.0)||q->loop||q->chunk.empty()) ok=false; }
    CHECK(ok,"10 repeats at 2.0 + 4k, len 4.0, rate 1 (%zu items)",g_tracks[0]->items.size()); }
  StopCell((MediaTrack*)g_tracks[0], g0);
  for(auto* i:g_tracks[0]->items) delete i; g_tracks[0]->items.clear();
  g_bar=2.4; g_play_pos=1.0; LaunchClip((MediaTrack*)g_tracks[0], g0);
  CHECK(g_tracks[0]->items.size()==10&&NEAR(g_tracks[0]->items[0]->len,4.8)&&NEAR(g_tracks[0]->items[0]->rate,1.0),"100 BPM: len=%f rate=%f",g_tracks[0]->items[0]->len,g_tracks[0]->items[0]->rate);
  g_bar=2.0;

  printf("M2b: MIDI item that is NOT a whole number of bars (3.5 s at a 2 s bar) is stretched onto 2 bars\n");
  for(auto* i:g_tracks[0]->items) delete i; g_tracks[0]->items.clear(); S.staged.clear();
  { MItem* mi=new MItem; mi->pos=8.0; mi->len=3.5; mi->midi=true; mi->sel=true; mi->tr=g_tracks[2]; mi->src.path="inproject"; g_tracks[2]->items.push_back(mi);
    g_seltrack=g_tracks[0]; Engine_DoAction(2); mi->sel=false; }
  g_state=1; g_play_pos=1.0; S.prev_play_state=1;
  LaunchClip((MediaTrack*)g_tracks[0], g0);
  { bool ok=g_tracks[0]->items.size()==10; for(size_t k=0;k<g_tracks[0]->items.size();k++){ MItem* q=g_tracks[0]->items[k]; if(!NEAR(q->pos,2.0+4.0*k)||!NEAR(q->len,4.0)||!NEAR(q->rate,3.5/4.0)) ok=false; }
    CHECK(ok,"10 repeats, each exactly 2 bars (4.0 s), playrate %f",3.5/4.0);
    CHECK(S.staged[g0].warp_rate.has_value(),"warp flagged for the UI"); }

  printf("M3: a .mid FILE cell is warped like audio again\n");
  for(auto* i:g_tracks[0]->items) delete i; g_tracks[0]->items.clear();
  { Staged ms; ms.path="/x/groove.mid"; ms.name="groove"; S.staged[g0]=ms; }
  g_insert_len=3.3; g_play_pos=1.0; g_state=1;
  LaunchClip((MediaTrack*)g_tracks[0], g0);
  CHECK(NEAR(g_tracks[0]->items.back()->rate,3.3/4.0)&&S.staged[g0].warp_rate.has_value(),"rate=%f",g_tracks[0]->items.back()->rate);
  g_insert_len=4.0;

  printf("T7: press Rec twice while cueing -> cancelled\n");
  for(auto* i:g_tracks[0]->items) delete i; g_tracks[0]->items.clear(); S.staged.clear();
  g_state=1; g_play_pos=3.0; S.prev_play_state=1;
  Engine_DoAction(7); CHECK(S.is_recording_active,"cueing");
  Engine_DoAction(7); CHECK(!S.is_recording_active && !g_tracks[0]->arm,"cancelled, track disarmed");

  // ============================ new in this build ============================
  auto reset_all=[&](){ for(auto* t2:g_tracks){ for(auto* i:t2->items) delete i; t2->items.clear(); } S.staged.clear(); S.pending_transport_stop.reset(); S.held_guid.clear(); S.repeat_guid.clear(); S.last_launched_guid.clear(); S.quant_index=4; S.auto_warp=true; S.fade_on_launch=true; S.fade_on_stop=true; g_bar=2.0; g_insert_len=4.0; g_src_len=10.0; g_state=1; g_play_pos=1.0; S.prev_play_state=1; g_cursor=0; g_seltrack=g_tracks[0]; };
  const std::string gA=TrackGuid((MediaTrack*)g_tracks[0]), gB=TrackGuid((MediaTrack*)g_tracks[1]), gC=TrackGuid((MediaTrack*)g_tracks[2]);
  auto mk=[&](const char* n){ Staged x; x.path=std::string("/x/")+n+".wav"; x.name=n; return x; };

  printf("F1: follow action 'Next' after 2 bars: A ends exactly where B begins (6.0), selection and cursor untouched\n");
  reset_all();
  S.staged[gA]=mk("A"); S.staged[gB]=mk("B"); S.staged[gA].cs.fa_a=FA_NEXT; S.staged[gA].cs.fa_chance=100; S.staged[gA].cs.fa_bars=2;
  LaunchClip((MediaTrack*)g_tracks[0], gA);                       // A at 2.0, follow due at 2.0 + 4.0 = 6.0
  CHECK(S.staged[gA].fa_armed&&NEAR(S.staged[gA].fa_due,6.0),"due=%f",S.staged[gA].fa_due);
  g_cursor=1.23; g_play_pos=5.0; Engine_Tick();
  CHECK(g_tracks[1]->items.empty(),"too early: nothing happens yet");
  g_play_pos=5.45; Engine_Tick();
  { MItem* a=g_tracks[0]->items.front();
    CHECK(NEAR(a->pos+a->len,6.0)&&a->fout>0,"A cut at 6.0 with fade-out (end=%f)",a->pos+a->len);
    CHECK(!g_tracks[1]->items.empty()&&NEAR(g_tracks[1]->items.front()->pos,6.0)&&NEAR(g_tracks[1]->items.front()->fin,0.01),"B placed at 6.0 with fade-in");
    CHECK(S.staged[gA].stopped&&!S.staged[gB].stopped,"A stopped, B playing");
    CHECK(g_seltrack==g_tracks[0]&&NEAR(g_cursor,1.23),"selection and edit cursor untouched"); }

  printf("F2: chance 0%% -> action B (Stop) runs instead\n");
  reset_all();
  S.staged[gA]=mk("A"); S.staged[gB]=mk("B"); { auto& c=S.staged[gA].cs; c.fa_a=FA_NEXT; c.fa_b=FA_STOP; c.fa_chance=0; c.fa_bars=2; }
  LaunchClip((MediaTrack*)g_tracks[0], gA); g_play_pos=5.45; Engine_Tick();
  CHECK(g_tracks[1]->items.empty()&&S.staged[gA].stopped&&NEAR(g_tracks[0]->items.front()->pos+g_tracks[0]->items.front()->len,6.0),"A stopped at 6.0, B untouched");

  printf("F3: stopping A before the follow time arrives cancels the scheduled hand-over\n");
  reset_all();
  S.staged[gA]=mk("A"); S.staged[gB]=mk("B"); { auto& c=S.staged[gA].cs; c.fa_a=FA_NEXT; c.fa_chance=100; c.fa_bars=2; }
  LaunchClip((MediaTrack*)g_tracks[0], gA); g_play_pos=5.45; Engine_Tick();   // B already queued for 6.0
  CHECK(!g_tracks[1]->items.empty(),"B queued");
  g_play_pos=5.5; StopCell((MediaTrack*)g_tracks[0], gA);
  CHECK(g_tracks[1]->items.empty()&&S.staged[gB].stopped,"B's queued start removed");

  printf("F4: Play Again restarts the clip on the follow bar; Previous/Last wrap around the cells\n");
  reset_all();
  S.staged[gA]=mk("A"); S.staged[gA].cs.fa_a=FA_AGAIN; S.staged[gA].cs.fa_chance=100; S.staged[gA].cs.fa_bars=2;
  LaunchClip((MediaTrack*)g_tracks[0], gA); g_play_pos=5.45; Engine_Tick();
  CHECK(g_tracks[0]->items.size()==2&&NEAR(g_tracks[0]->items[0]->pos+g_tracks[0]->items[0]->len,6.0)&&NEAR(g_tracks[0]->items[1]->pos,6.0),"old pass cut at 6.0, new pass starts there (%zu items)",g_tracks[0]->items.size());
  reset_all();
  S.staged[gA]=mk("A"); S.staged[gB]=mk("B"); S.staged[gC]=mk("C"); S.staged[gA].cs.fa_a=FA_PREV; S.staged[gA].cs.fa_chance=100; S.staged[gA].cs.fa_bars=2;
  LaunchClip((MediaTrack*)g_tracks[0], gA); g_play_pos=5.45; Engine_Tick();
  CHECK(!g_tracks[2]->items.empty()&&g_tracks[1]->items.empty(),"Previous of the first cell wraps to the last (C)");

  printf("L1: launch modes - Toggle\n");
  reset_all(); S.staged[gA]=mk("A"); S.staged[gA].cs.mode=LM_TOGGLE;
  Engine_CellPress((MediaTrack*)g_tracks[0], gA); CHECK(!g_tracks[0]->items.empty()&&!S.staged[gA].stopped,"1st press launches");
  g_play_pos=2.5; Engine_CellPress((MediaTrack*)g_tracks[0], gA); CHECK(S.staged[gA].stopped,"2nd press stops");

  printf("L2: launch modes - Gate (plays while held, release stops)\n");
  reset_all(); S.staged[gA]=mk("A"); S.staged[gA].cs.mode=LM_GATE;
  Engine_CellPress((MediaTrack*)g_tracks[0], gA); CHECK(!S.staged[gA].stopped,"held: launched");
  g_play_pos=1.2; Engine_CellRelease(gA); CHECK(S.staged[gA].stopped&&g_tracks[0]->items.empty(),"released before the launch point: it never starts");

  printf("L3: launch modes - Repeat retriggers on the grid while held\n");
  reset_all(); S.staged[gA]=mk("A"); S.staged[gA].cs.mode=LM_REPEAT; g_play_pos=2.5;
  Engine_CellPress((MediaTrack*)g_tracks[0], gA);              // first at 4.0
  g_play_pos=5.7; Engine_Tick();                               // retrigger due at 6.0
  { bool has6=false, has4=false; for(auto* q:g_tracks[0]->items){ if(NEAR(q->pos,6.0)) has6=true; if(NEAR(q->pos,4.0)) has4=true; }
    CHECK(has4&&has6,"retriggered at 6.0 after 4.0 (%zu items)",g_tracks[0]->items.size()); }
  Engine_CellRelease(gA); CHECK(S.staged[gA].stopped,"release stops it");

  printf("L4: legato - the new clip takes over at the phase of the playing one\n");
  reset_all(); g_src_len=4.0; g_insert_len=4.0;
  S.staged[gA]=mk("A"); S.staged[gB]=mk("B"); S.staged[gB].cs.legato=true;
  LaunchClip((MediaTrack*)g_tracks[0], gA);                    // A: 2.0 .. (4 s passes)
  g_play_pos=3.0; LaunchClip((MediaTrack*)g_tracks[1], gB);    // B at the next bar, 4.0 -> A is 2.0 s into its pass
  { std::vector<MItem*>& it=g_tracks[1]->items;
    CHECK(!it.empty()&&NEAR(it[0]->pos,4.0)&&NEAR(it[0]->startoffs,2.0)&&NEAR(it[0]->len,2.0),"first item starts mid-loop: pos=%f offs=%f len=%f",it[0]->pos,it[0]->startoffs,it[0]->len);
    CHECK(it.size()>1&&NEAR(it[1]->pos,6.0)&&NEAR(it[1]->len,4.0)&&NEAR(it[1]->startoffs,0.0),"then full repetitions from 6.0"); }
  g_src_len=10.0;

  printf("S1: Stop All stops every cell on the grid, the transport keeps playing\n");
  reset_all(); S.staged[gA]=mk("A"); S.staged[gB]=mk("B");
  LaunchClip((MediaTrack*)g_tracks[0], gA); LaunchClip((MediaTrack*)g_tracks[1], gB); g_play_pos=2.6;
  Engine_DoAction(28);
  CHECK(S.staged[gA].stopped&&S.staged[gB].stopped&&g_state==1,"all stopped, state=%d",g_state);
  CHECK(NEAR(g_tracks[0]->items.front()->pos+g_tracks[0]->items.front()->len,4.0)&&NEAR(g_tracks[1]->items.front()->pos+g_tracks[1]->items.front()->len,4.0),"both cut at the next bar 4.0");

  printf("C1: per-clip settings: quantise override, warp off, gain, transpose\n");
  reset_all(); S.staged[gA]=mk("A"); { auto& c=S.staged[gA].cs; c.quant=2; c.warp=1; c.gain_db=-6.0; c.transpose=3; }
  g_insert_len=3.3; g_play_pos=2.5; LaunchClip((MediaTrack*)g_tracks[0], gA);
  { MItem* a=g_tracks[0]->items.back();
    CHECK(NEAR(a->pos,3.0),"clip quantise 1/4 overrides the global bar: pos=%f",a->pos);
    CHECK(NEAR(a->rate,1.0),"warp Off for this clip: rate=%f",a->rate);
    CHECK(NEAR(a->vol,std::pow(10.0,-6.0/20.0))&&NEAR(a->pitch,3.0),"gain %f, pitch %f",a->vol,a->pitch); }

  printf("C2: clip settings are saved with the project and restored (docked or floating)\n");
  reset_all(); S.staged[gA]=mk("A"); { auto& c=S.staged[gA].cs; c.mode=LM_GATE; c.legato=true; c.quant=5; c.warp=2; c.gain_db=-3.5; c.transpose=-2; c.fa_a=FA_NEXT; c.fa_b=FA_ANY; c.fa_chance=70; c.fa_bars=4; }
  SaveCellMemory(); Engine_Open();
  { const ClipSettings& c=S.staged[gA].cs;
    CHECK(c.mode==LM_GATE&&c.legato&&c.quant==5&&c.warp==2&&NEAR(c.gain_db,-3.5)&&c.transpose==-2&&c.fa_a==FA_NEXT&&c.fa_b==FA_ANY&&c.fa_chance==70&&c.fa_bars==4,"all settings restored"); }

  printf("R1: MIDI recording (virtual keyboard): exact bars, whole item kept, repeats replayed from it\n");
  reset_all(); g_rec_midi=true; g_state=0; g_cursor=0.3; S.prev_play_state=0; S.record_bar_length=2; g_seltrack=g_tracks[0];
  Engine_DoAction(7);
  Engine_Tick(); g_play_pos=6.04; Engine_Tick();
  { auto& v=g_tracks[0]->items;
    CHECK(S.staged.count(gA)&&S.staged[gA].path=="(MIDI item)"&&!S.staged[gA].midi_chunk.empty(),"cell holds the MIDI item");
    CHECK(S.staged[gA].midi_len_qn&&NEAR(*S.staged[gA].midi_len_qn,8.0),"length = 2 bars = 8 QN: %f",S.staged[gA].midi_len_qn.value_or(-1));
    bool ok=v.size()==11; for(size_t k=0;k<v.size();k++) if(!NEAR(v[k]->pos,2.0+4.0*k)||!NEAR(v[k]->len,4.0)||v[k]->loop) ok=false;
    CHECK(ok,"11 back-to-back items, each exactly 2 bars (%zu items)",v.size()); }
  Engine_DoAction(23);
  CHECK(g_tracks[0]->items.empty()&&!S.staged.count(gA),"Undo Rec removes the MIDI recording");
  g_rec_midi=false;

  // ============================ MIDI keys / virtual keyboard ============================
  struct MEv { int seq; unsigned char b[3]; };
  static std::vector<MEv> g_mev; static int g_mseq=0;
  auto midi_send=[&](unsigned char st,unsigned char d1,unsigned char d2){ g_mev.push_back({++g_mseq,{st,d1,d2}}); };
  Engine_SetMidiRecentApi([](int idx,char* buf,int* sz,int* ts,int* dev,double* pp,int* lc)->int{
    if(idx<0||idx>=(int)g_mev.size()) return 0; const MEv& e=g_mev[g_mev.size()-1-idx];   // newest first
    buf[0]=(char)e.b[0]; buf[1]=(char)e.b[1]; buf[2]=(char)e.b[2]; *sz=3; *ts=0; *dev=62; *pp=0; *lc=0; return e.seq; });

  printf("K1: quick-map, then virtual keyboard notes launch/stop cells (note numbers, not velocities)\n");
  reset_all(); S.staged[gA]=mk("A"); S.staged[gB]=mk("B");
  g_mev.push_back({++g_mseq,{0x90,99,100}});           // pre-existing history must be ignored
  Engine_Open(); S.staged[gA]=mk("A"); S.staged[gB]=mk("B");
  Engine_QuickMapKeys();
  g_state=1; g_play_pos=1.0; S.prev_play_state=1; Engine_Tick();
  CHECK(g_tracks[0]->items.empty(),"old history not replayed");
  midi_send(0x90,60,127); Engine_Tick();                 // C4 -> launch cell 1
  CHECK(!g_tracks[0]->items.empty()&&!S.staged[gA].stopped,"C4 launches cell 1");
  midi_send(0x90,62,127); Engine_Tick();                 // D4 -> launch cell 2 (same velocity!)
  CHECK(!g_tracks[1]->items.empty(),"D4 launches cell 2 (same velocity, different note)");
  Engine_Tick(); Engine_Tick(); CHECK(g_tracks[1]->items.size()==1,"events are consumed once");
  g_play_pos=2.5; midi_send(0x90,67,100); Engine_Tick();   // G4 -> stop cell 1
  CHECK(S.staged[gA].stopped,"G4 stops cell 1");
  midi_send(0x90,74,100); Engine_Tick();                   // D5 -> stop all
  CHECK(S.staged[gB].stopped&&g_state==1,"D5 stops all clips, transport keeps playing");

  printf("K2: Gate mode sees the note-off; keys are ignored while recording or when switched off\n");
  reset_all(); S.staged[gA]=mk("A"); S.staged[gA].cs.mode=LM_GATE; Engine_QuickMapKeys();
  midi_send(0x90,60,127); Engine_Tick(); CHECK(!S.staged[gA].stopped,"note-on holds");
  midi_send(0x80,60,0); Engine_Tick(); CHECK(S.staged[gA].stopped,"note-off releases (stops)");
  midi_send(0x90,60,127); midi_send(0x90,60,0); Engine_Tick();   // velocity-0 note-on == note-off
  CHECK(S.staged[gA].stopped,"note-on velocity 0 counts as release");
  reset_all(); S.staged[gA]=mk("A"); Engine_QuickMapKeys(); S.midi_keys_on=false;
  midi_send(0x90,60,127); Engine_Tick(); CHECK(g_tracks[0]->items.empty(),"MIDI keys off: nothing happens");
  S.midi_keys_on=true; S.is_recording_active=true;
  midi_send(0x90,60,127); Engine_Tick(); CHECK(g_tracks[0]->items.empty(),"while recording the keyboard only plays");
  S.is_recording_active=false;

  printf("K3: learn by note number from the keyboard, saved with the project\n");
  reset_all(); S.staged[gA]=mk("A"); S.note_map.clear();
  Engine_EnterLearn(13,"Cell 1 LAUNCH");
  midi_send(0x90,48,90); Engine_Tick();
  CHECK(!S.learn_mode&&S.note_map.count((0x90<<8)|48)&&S.note_map[(0x90<<8)|48]==13,"note 48 learned for cell 1");
  CHECK(g_tracks[0]->items.empty(),"the learning press itself doesn't launch");
  SaveCellMemory(); Engine_Open();
  CHECK(S.note_map.count((0x90<<8)|48)&&S.note_map[(0x90<<8)|48]==13,"mapping restored on reopen");
  S.staged[gA]=mk("A"); g_state=1; g_play_pos=1.0; S.prev_play_state=1; midi_send(0x90,48,40); Engine_Tick();
  CHECK(!g_tracks[0]->items.empty(),"a soft note 48 launches it (velocity irrelevant)");
  Engine_ClearKeyMap(); CHECK(S.note_map.empty(),"mappings cleared");
  Engine_SetMidiRecentApi(nullptr);

  printf("V57: one-shot, quantise bits, audition, clear all\n");
  reset_all(); S.auto_warp=false;
  { Staged o; o.path="/x/o.wav"; o.name="o"; o.cs.oneshot=true; S.staged[g0]=o; g_play_pos=1.0; LaunchClip((MediaTrack*)g_tracks[0], g0);
    CHECK(g_tracks[0]->items.size()==1 && !g_tracks[0]->items[0]->loop,"one-shot placed once, not looped");
    g_play_pos=50.0; Engine_Tick(); CHECK(S.staged[g0].stopped,"one-shot finishes"); }
  reset_all(); S.auto_warp=false; S.quant_mode=0;
  { Staged o; o.path="/x/o.wav"; o.name="o"; S.staged[g0]=o; g_play_pos=1.0; LaunchClip((MediaTrack*)g_tracks[0], g0);
    CHECK(!g_tracks[0]->items.empty() && g_tracks[0]->items[0]->pos<1.2,"quantise off launches now"); }
  S.quant_mode=3; reset_all(); S.auto_warp=false; S.audition=true;
  { Staged o; o.path="/x/o.wav"; o.name="o"; S.staged[g0]=o; g_play_pos=1.0; LaunchClip((MediaTrack*)g_tracks[0], g0);
    Engine_ToggleAudition(); CHECK(g_tracks[0]->items.empty() && !S.audition,"leaving audition removes its clips");
    LaunchClip((MediaTrack*)g_tracks[0], g0); Engine_ClearAll(); CHECK(g_tracks[0]->items.empty() && S.staged[g0].stopped,"clear all media"); }

  printf("\n%s (%d failure%s)\n", g_fail?"FAILED":"ALL PASSED", g_fail, g_fail==1?"":"s");
  return g_fail;
}
