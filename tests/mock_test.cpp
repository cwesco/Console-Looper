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
struct MItem { double pos=0,len=0,startoffs=0,fin=0,fout=0; bool sel=false,loop=false; Src src; MTrack* tr=nullptr; };
struct MTrack { GUID g; std::string name; std::vector<MItem*> items; bool arm=false; };

static std::vector<MTrack*> g_tracks;
static MTrack* g_seltrack = nullptr;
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
  MItem* it = new MItem; it->pos = g_rec_start; it->len = g_play_pos - g_rec_start; it->src.path = "rec.wav"; it->sel = true; it->tr = g_rec_track;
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
  TimeMap2_timeToQN = [](ReaProject*, double t){ return t*2.0; };
  TimeMap2_QNToTime = [](ReaProject*, double q){ return q/2.0; };
  GetMediaSourceLength = [](PCM_source*, bool* qn){ if(qn)*qn=false; return 10.0; };
  GetMediaItem_Track = [](MediaItem* i)->MediaTrack*{ return (MediaTrack*)I(i)->tr; };
  GetSelectedMediaItem = [](ReaProject*, int)->MediaItem*{ for(auto* t:g_tracks) for(auto* i:t->items) if(i->sel) return (MediaItem*)i; return nullptr; };
  ColorFromNative = [](int, int* r, int* g, int* b){ *r=*g=*b=0; };
  CountTrackMediaItems = [](MediaTrack* t){ return (int)T(t)->items.size(); };
  CountTracks = [](ReaProject*){ return (int)g_tracks.size(); };
  DeleteTrack = [](MediaTrack*){};
  DeleteTrackMediaItem = [](MediaTrack* t, MediaItem* i){ auto& v=T(t)->items; for(size_t k=0;k<v.size();k++) if(v[k]==I(i)){v.erase(v.begin()+k);return true;} return false; };
  EnumProjExtState = [](ReaProject*, const char*, int, char*, int, char*, int){ return false; };
  EnumProjects = [](int, char*, int)->ReaProject*{ return (ReaProject*)0x1; };
  GetActiveTake = [](MediaItem* i)->MediaItem_Take*{ return (MediaItem_Take*)i; };
  GetCursorPosition = [](){ return g_cursor; };
  GetMediaItemInfo_Value = [](MediaItem* i, const char* k){ MItem* m=I(i); if(!strcmp(k,"D_POSITION"))return m->pos; if(!strcmp(k,"D_LENGTH"))return m->len; if(!strcmp(k,"D_FADEINLEN"))return m->fin; if(!strcmp(k,"D_FADEOUTLEN"))return m->fout; return 0.0; };
  GetMediaItemTakeInfo_Value = [](MediaItem_Take* t, const char* k){ MItem* m=(MItem*)t; if(!strcmp(k,"D_STARTOFFS"))return m->startoffs; if(!strcmp(k,"D_PLAYRATE"))return 1.0; return 0.0; };
  GetMediaItemTake_Source = [](MediaItem_Take* t)->PCM_source*{ return (PCM_source*)&((MItem*)t)->src; };
  GetMediaSourceFileName = [](PCM_source* s, char* b, int n){ snprintf(b,n,"%s",((Src*)s)->path.c_str()); };
  GetMediaTrackInfo_Value = [](MediaTrack*, const char*){ return 0.0; };
  GetToggleCommandState = [](int){ return 0; };
  GetPlayPosition = [](){ return g_play_pos; };
  GetPlayPosition2 = [](){ return g_play_pos + kAhead; };
  GetPlayState = [](){ return g_state; };
  GetProjExtState = [](ReaProject*, const char*, const char*, char* b, int){ b[0]=0; return 0; };
  GetSelectedTrack = [](ReaProject*, int)->MediaTrack*{ return (MediaTrack*)g_seltrack; };
  GetSetMediaTrackInfo_String = [](MediaTrack* t, const char* k, char* s, bool set){ if(!strcmp(k,"P_NAME")){ if(set) T(t)->name=s; else snprintf(s,64,"%s",T(t)->name.c_str()); } return true; };
  GetTakeName = [](MediaItem_Take*)->const char*{ return "take"; };
  GetTrack = [](ReaProject*, int i)->MediaTrack*{ return (i>=0&&i<(int)g_tracks.size())?(MediaTrack*)g_tracks[i]:nullptr; };
  GetTrackGUID = [](MediaTrack* t)->GUID*{ return &T(t)->g; };
  GetTrackMediaItem = [](MediaTrack* t, int i)->MediaItem*{ return (MediaItem*)T(t)->items[i]; };
  GetTrackName = [](MediaTrack* t, char* b, int n){ snprintf(b,n,"%s",T(t)->name.c_str()); return true; };
  GetUserFileNameForRead = [](char*, const char*, const char*){ return false; };
  InsertMedia = [](const char* f, int)->int{ MItem* it=new MItem; it->pos=g_cursor; it->len=4.0; it->src.path=f; it->tr=g_seltrack; g_seltrack->items.push_back(it); return 1; };
  InsertTrackAtIndex = [](int, bool){};
  Main_OnCommand = [](int c, int){
    if (c==1007){ g_state=1; g_play_pos=g_cursor; }
    else if (c==1016){ if(g_state&4) finalize_record(); g_state=0; }
    else if (c==1013){ if(g_state&4){ finalize_record(); g_state &= ~4; } else { if(!(g_state&1)){ g_state=5; g_play_pos=g_cursor; g_rec_start=g_cursor; } else { g_state|=4; g_rec_start=g_play_pos; } g_rec_track=g_seltrack; } }
    else if (c==41385){ for(auto* t:g_tracks) for(auto* i:t->items) if(i->sel) i->src.path="glued.wav"; }
  };
  SetEditCurPos = [](double t, bool, bool){ g_cursor=t; };
  SetMediaItemInfo_Value = [](MediaItem* i, const char* k, double v){ MItem* m=I(i); if(!strcmp(k,"D_POSITION"))m->pos=v; else if(!strcmp(k,"D_LENGTH"))m->len=v; else if(!strcmp(k,"B_LOOPSRC"))m->loop=v!=0; else if(!strcmp(k,"D_FADEINLEN"))m->fin=v; else if(!strcmp(k,"D_FADEOUTLEN"))m->fout=v; return true; };
  SetMediaItemTakeInfo_Value = [](MediaItem_Take* t, const char* k, double v){ if(!strcmp(k,"D_STARTOFFS")) ((MItem*)t)->startoffs=v; return true; };
  SetMediaTrackInfo_Value = [](MediaTrack* t, const char* k, double v){ if(!strcmp(k,"I_RECARM")) T(t)->arm=v!=0; return true; };
  SetOnlyTrackSelected = [](MediaTrack* t){ g_seltrack=T(t); };
  SetProjExtState = [](ReaProject*, const char*, const char*, const char*){ return 0; };
  ShowConsoleMsg = [](const char* m){ printf("  [console] %s", m); };
  TimeMap2_timeToBeats = [](ReaProject*, double t, int* m, int*, double*, int*){ int mm=(int)std::floor(t/2.0); if(m)*m=mm; return (t-mm*2.0)*2.0; };
  TimeMap_GetMeasureInfo = [](ReaProject*, int m, double*, double*, int*, int*, double*){ return m*2.0; };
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

  printf("T8: relaunch a PLAYING clip mid-playback: old pass cut at next bar (with fade-out), new pass starts there (fade-in)\n");
  for(auto* i:g_tracks[0]->items) delete i; g_tracks[0]->items.clear();
  S.staged[g0]=st; g_state=1; g_play_pos=1.0; S.prev_play_state=1; S.fade_on_launch=true; S.fade_on_stop=true; S.fade_in_ms=10; S.fade_out_ms=10;
  LaunchClip((MediaTrack*)g_tracks[0], g0);           // first pass at 2.0
  g_play_pos=2.5; LaunchClip((MediaTrack*)g_tracks[0], g0);   // click again while playing
  CHECK(g_tracks[0]->items.size()==2,"2 items (%zu)",g_tracks[0]->items.size());
  { MItem* a=g_tracks[0]->items[0]; MItem* b=g_tracks[0]->items[1];
    CHECK(NEAR(a->pos,2.0)&&NEAR(a->len,2.0),"old pass cut at 4.0: len=%f",a->len);
    CHECK(NEAR(a->fout,0.010),"old pass fades out: %f",a->fout);
    CHECK(NEAR(b->pos,4.0)&&NEAR(b->fin,0.010),"new pass at 4.0 with fade-in: pos=%f fin=%f",b->pos,b->fin);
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

  printf("T11: Grab = the selected clip, exactly as trimmed (other track, offset+length kept)\n");
  { MItem* c=new MItem; c->pos=0;c->len=2.0;c->startoffs=0.5;c->src.path="clip2.wav";c->sel=true;c->tr=g_tracks[1]; g_tracks[1]->items.push_back(c);
    g_seltrack=g_tracks[0];
    Engine_DoAction(2);
    const std::string g1=TrackGuid((MediaTrack*)g_tracks[1]);
    CHECK(S.staged.count(g1)&&S.staged[g1].path=="clip2.wav"&&S.staged[g1].loop_len&&NEAR(*S.staged[g1].loop_len,2.0)&&NEAR(*S.staged[g1].src_offset,0.5),"trimmed clip kept exactly");
    c->startoffs=0;c->len=10.0; S.staged.erase(g1); Engine_DoAction(2);
    CHECK(S.staged.count(g1)&&!S.staged[g1].loop_len,"untrimmed clip stored as plain file");
    c->sel=false; S.staged.erase(g1); Engine_DoAction(2);
    CHECK(!S.staged.count(g1),"nothing selected -> nothing grabbed"); }

  printf("T7: press Rec twice while cueing -> cancelled\n");
  for(auto* i:g_tracks[0]->items) delete i; g_tracks[0]->items.clear(); S.staged.clear();
  g_state=1; g_play_pos=3.0; S.prev_play_state=1;
  Engine_DoAction(7); CHECK(S.is_recording_active,"cueing");
  Engine_DoAction(7); CHECK(!S.is_recording_active && !g_tracks[0]->arm,"cancelled, track disarmed");

  printf("\n%s (%d failure%s)\n", g_fail?"FAILED":"ALL PASSED", g_fail, g_fail==1?"":"s");
  return g_fail;
}
