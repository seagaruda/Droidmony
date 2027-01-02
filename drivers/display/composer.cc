// The display: replaces the vendor's libdisplay_composer_vdi_impl. The screen, or the inner and the outer one of a phone that folds, or the screen and a monitor; their frames go to Android as shared buffers, without a copy (native/screen.cc, protocol/disp.h).
// A single full-screen layer is shown directly. Several (the user interface and videos below it) are put together by Android. What it cannot do
// (rotated layers) goes back to render_service for GPU composition.
#include "link.h"
#include "ohos.h"
#include "gpu_backend.h"
#include "present.h"
#include "fence_copies.h"
static bool strict;
enum { OK=0, FAIL=-1, BAD=-3, UNSUPPORTED=-5 }; enum { CLIENT=0, DEVICE=1 };
#define LOG(l,...) HiLogPrint(3,l,0xD001400,"mshdisp",__VA_ARGS__)
struct Rect { int x,y,w,h; };
struct Mode { int w,h; u32 rate; int id; }; struct ModeExt { int w,h; u32 rate; int id; u64 group; };
struct Cap { u64 name[3]; int type; u32 phyw,phyh,layers,virt; bool wb; u32 nprop; Vec<u64> props; };
struct Layer { bool used,wanted_client,told; int type; Rect dst,crop; u32 z; int fence; NB nb; bool has; int last; u32 alpha,blend,color; int tr; float over; };
enum { MAXL=12 }; struct Frame { NB nb; int fence; u64 seq; u32 n; PL l[MAXL]; int fences[MAXL]; float over[MAXL]; }; // over: disp.h
typedef void(*vblank_t)(u32,u64,void*); typedef void(*hot_t)(u32,bool,void*); typedef void(*mode_t_)(u32,u64,void*);
struct Given { int fd; u64 seq,at; };
struct Ticket { u64 seq=0; int fd=-1; msh_gpu::FenceCopies copies; };
struct Disp { u32 id=0; Ctx*c=nullptr; int SW=3120,SH=2080,HZ=60,DPI=264; pthread_mutex_t M=PTHREAD_MUTEX_INITIALIZER; pthread_cond_t CV=PTHREAD_COND_INITIALIZER; bool started=false,pipelined=false;
  Layer L[65]; NB fb; int fbfence=-1; bool hasfb=false,use_layer=false; u32 shown=0,nstack=0,stack[MAXL]; u32 power=0,light=255; Frame Qf[16]; u32 qh=0,qt=0; bool vson=false; u64 frames=0,sig=0; Given given[256]; u32 gh=0,gt=0; u64 late=0;
  msh_gpu::Present present, issued; Ticket tickets[16]; };
// The window manager of a phone that folds knows its inner screen as 0 and its outer one as 5 (OpenHarmony: fold_screen_base_policy.cpp).
enum { MONITOR=1, OUTER=5 }; static Ctx X1; [[clang::no_destroy]] static Disp Ds[2]; static hot_t hot; static void*hotd;
// The service copies every fence it gets from here into its answer and leaves the original open: two a frame, so after 16384 frames the process had no
// file numbers left, no frame could be committed and the screen flickered between old buffers. So the fences are closed here, 16 frames after they were
// handed out, and only if the number still is that very fence (the kernel names it "...-SEQ").
struct SyncInfo { char name[32]; int status; u32 flags,n,pad; u64 p; };
// This kernel's name is longer than the field, so the number is cut off, and a finished fence has another name altogether: by the name nothing was ever closed, and after
// some minutes of use the file numbers ran out.
// So every fence gets a mark of its own when it is handed out: the signal number of its open file (F_SETSIG), which nothing uses.
static int mark(u64 seq){ return 33+(int)(seq%30); }
static bool is_fence(int fd,u64 seq,int*status){ SyncInfo i; memset(&i,0,sizeof i); if(ioctl(fd,_IOWR('>',4,SyncInfo),&i)||fcntl(fd,11)!=mark(seq))return false; *status=i.status; return true; }
static void reap(Disp&D){ while(D.gt!=D.gh){ Given&g=D.given[D.gt&255]; int st=0; if(D.gh-D.gt<250&&g.at+16>D.frames)return; if(is_fence(g.fd,g.seq,&st)){ if(!st&&D.gh-D.gt<250)return; close(g.fd); } D.gt++; } }
// Without a fence (-1) the service takes the buffer for free and draws into it. When none could be made for a picture that is not shown yet, the wait is here; once for each picture, and not for ever.
static void wait_shown(Disp&D,u64 seq){ if(D.late==seq)return; static u32 said; if(said++<20)LOG(6,"no fence for picture %{public}llu: %{public}d",(unsigned long long)seq,errno);
  for(int i=0;i<200;i++){ if(__atomic_load_n(&D.c->done,__ATOMIC_ACQUIRE)>=seq)return; pthread_mutex_unlock(&D.M); usleep(1000); pthread_mutex_lock(&D.M); } D.late=seq; }
static int hand(Disp&D,u64 seq){ reap(D);
  int fd=seq_fd(*D.c,seq); if(fd==NO_FENCE)wait_shown(D,seq); if(fd<0)return -1;
  fcntl(fd,10,mark(seq));
  D.given[D.gh++&255]={fd,seq,D.frames}; return fd; } // D.M is held
// The Android app shows the buffers themselves; the fences of the drawings go with them, nobody waits here. Its answers: a beat for every refresh and the number of the latest frame on the screen.
static msh_gpu::VBlankClock vsync_clock;
static void put(DMsg&m,const PL&p,int fence,int*fds,int&nf){ DLayer&d=m.l[m.n++]; memset(&d,0,sizeof d); d.ino=p.nb.off; memcpy(d.dst,p.dst,16); memcpy(d.crop,p.crop,16); d.alpha=(float)p.alpha/255; d.fmt=p.nb.fmt; d.flags=p.flags|(p.blend==0||p.nb.fmt==11||p.nb.fmt==3?2:0); d.color=p.color; d.fence=-1; if(fence>=0){ d.fence=nf; fds[nf++]=fence; } }
static bool canExport=false, checkedExport=false;
static void stopDisplay(Disp&D){
  D.present.disconnect();
  D.issued.disconnect();
  for(auto&t:D.tickets)if(t.fd>=0){ close(t.fd); t.fd=-1; }
}
static bool ticket(Disp&D,u64 seq,int&dst){
  dst=-1;
  if(!seq)return true;
  if(!D.pipelined)return D.present.wait(D.M,seq);
  if(!D.issued.wait(D.M,seq)||D.present.disconnected())return false;
  if(D.present.wait(D.M,seq,0))return true;
  Ticket&t=D.tickets[seq&15];
  if(t.seq!=seq||t.fd<0)return false;
  if(!checkedExport){
    canExport=msh_gpu::FenceCopies::supported(t.fd);
    checkedExport=true;
    if(!canExport)LOG(5,"waiting for display release (no F_DUPFD_QUERY)");
  }
  if(canExport)dst=t.copies.issue(t.fd);
  return dst>=0||D.present.wait(D.M,seq);
}
static void*show(void*of){ Disp&D=*(Disp*)of; pthread_mutex_lock(&D.M); for(;;){ while(D.qh==D.qt)pthread_cond_wait(&D.CV,&D.M); Frame f=D.Qf[D.qt&15]; pthread_mutex_unlock(&D.M); DMsg m; memset(&m,0,D_HEAD); m.type=D_SHOW; m.seq=f.seq; int fds[D_MAXL+1],nf=0;
  if(f.n)for(u32 i=0;i<f.n;i++){ put(m,f.l[i],f.fences[i],fds,nf); m.l[m.n-1].over=f.over[i]; } else { PL p; memset(&p,0,sizeof p); p.nb=f.nb; p.dst[2]=D.SW; p.dst[3]=D.SH; p.crop[2]=(int)f.nb.w; p.crop[3]=(int)f.nb.h; p.alpha=255; p.flags=2; put(m,p,f.fence,fds,nf); m.l[0].over=f.over[0]; }
  if(!d_send(D.c->s,m,D_HEAD+m.n*sizeof(DLayer),fds,nf)){
    if(strict){ pthread_mutex_lock(&D.M); stopDisplay(D); pthread_cond_broadcast(&D.CV); pthread_mutex_unlock(&D.M); }
    else seq_done(*D.c,f.seq);
  } for(int i=0;i<nf;i++)close(fds[i]); pthread_mutex_lock(&D.M); D.qt++; pthread_cond_broadcast(&D.CV); } return nullptr; }
// Whom the beat is told. The service keeps only the callback that was registered last, for whichever screen, and lets go of the one before (OpenHarmony: display_composer_service.cpp).
static pthread_mutex_t VM=PTHREAD_MUTEX_INITIALIZER; static vblank_t vb; static void*vbd; static u32 vseq;
static void tick(u64 host){
  pthread_mutex_lock(&VM);
  u64 stamp=vsync_clock.next(now(),host);
  bool on=__atomic_load_n(&Ds[0].vson,__ATOMIC_RELAXED)||__atomic_load_n(&Ds[1].vson,__ATOMIC_RELAXED);
  auto f=stamp&&on?vb:nullptr;
  auto d=vbd;
  u32 s=f?++vseq:0;
  pthread_mutex_unlock(&VM);
  if(f)f(s,stamp,d);
}
// A monitor comes and goes. HarmonyOS is told in a thread of its own: it asks for the new screen's properties before the call returns, and the pictures of the first one must not wait for that.
static pthread_mutex_t PM=PTHREAD_MUTEX_INITIALIZER; static pthread_cond_t PC=PTHREAD_COND_INITIALIZER; static DMsg want; static u32 asked; static bool there;
static void ask(const DMsg*m){ pthread_mutex_lock(&PM); if(m)memcpy(&want,m,D_HEAD); asked++; pthread_cond_broadcast(&PC); pthread_mutex_unlock(&PM); }
static void*answers(void*of){
  Disp&D=*(Disp*)of; Ctx&c=*D.c; DMsg m; int fd=-1;
  while(d_recv(c.s,m,&fd)){
    if(m.type==D_VSYNC){ if(fd>=0)close(fd); tick(m.seq); }
    else if(m.type==D_PENDING&&strict&&D.pipelined){
      pthread_mutex_lock(&D.M);
      if(fd>=0&&m.seq){
        Ticket&t=D.tickets[m.seq&15];
        if(t.fd>=0){ t.copies.retire(t.fd); close(t.fd); }
        t.seq=m.seq; t.fd=fd; fd=-1;
        D.issued.finish(m.seq);
      } else {
        if(fd>=0){ close(fd); fd=-1; }
        stopDisplay(D);
      }
      pthread_mutex_unlock(&D.M);
    } else if(m.type==D_DONE){
      if(fd>=0)close(fd);
      if(strict){ pthread_mutex_lock(&D.M); D.present.finish(m.seq); pthread_mutex_unlock(&D.M); }
      else seq_done(c,m.seq);
    } else if(m.type==D_FAILED){
      if(fd>=0)close(fd);
      if(strict){ pthread_mutex_lock(&D.M); stopDisplay(D); pthread_mutex_unlock(&D.M); }
    } else if(m.type==D_PLUG&&!D.id){
      if(fd>=0)close(fd);
      ask(&m);
    } else if(fd>=0){ close(fd); }
    fd=-1;
  }
  LOG(6,"screen %{public}u: the app is gone",D.id);
  if(strict){ pthread_mutex_lock(&D.M); stopDisplay(D); pthread_mutex_unlock(&D.M); return nullptr; }
  for(;;){ seq_done(c,c.submits); usleep(100000); }
  return nullptr;
}
static void*beat(void*){ for(;;){ usleep(50000); tick(0); } return nullptr; } // nothing on the screen: slowly on
static bool open_screen(Disp&D,u32*screens=nullptr){
  Ctx&c=*D.c; if(c.s<0)c.s=d_connect(); if(c.s<0||(!strict&&!fences(c)))return false;
  DMsg m; memset(&m,0,D_HEAD); m.type=D_DISPLAY; m.n=D.id?1:0; m.fmt=strict?2:0;
  if(!d_send(c.s,m,D_HEAD,nullptr,0)||!d_recv(c.s,m,nullptr)||m.type!=D_HELLO)return false;
  D.SW=m.w; D.SH=m.h; D.HZ=m.hz; D.DPI=m.dpi; D.pipelined=strict&&m.fmt==2;
  if(screens)*screens=m.n;
  return true;
}
static void run_screen(Disp&D){ D.started=true; pthread_t t; pthread_create(&t,0,show,&D); pthread_create(&t,0,answers,&D); LOG(4,"screen %{public}u: %{public}dx%{public}d at %{public}d Hz (strict=%{public}d pipelined=%{public}d)",D.id,D.SW,D.SH,D.HZ,strict,D.pipelined); }
static void*plugs(void*){ Disp&D=Ds[1]; u32 seen=0; for(;;){ pthread_mutex_lock(&PM); while(seen==asked)pthread_cond_wait(&PC,&PM); seen=asked; int w=want.w,h=want.h,hz=want.hz,dpi=want.dpi; pthread_mutex_unlock(&PM); hot_t f=hot; void*d=hotd; if(!f||D.id==OUTER)continue;
  if(there){ there=false; f(MONITOR,false,d); __atomic_store_n(&D.vson,false,__ATOMIC_RELAXED); LOG(4,"monitor: gone"); }
  if(w<=0)continue;
  pthread_mutex_lock(&D.M); D.id=MONITOR; bool ok=D.started; if(ok){ for(u32 i=1;i<=64;i++){ Layer&l=D.L[i]; if(l.used&&l.fence>=0)close(l.fence); l.used=false; l.fence=-1; } D.hasfb=D.use_layer=false; D.nstack=D.shown=0; } else if((ok=open_screen(D)))run_screen(D); D.SW=w; D.SH=h; D.HZ=hz; D.DPI=dpi; pthread_mutex_unlock(&D.M);
  if(!ok){ LOG(6,"monitor: no connection"); continue; } there=true; f(MONITOR,true,d); LOG(4,"monitor: %{public}dx%{public}d at %{public}d Hz",w,h,hz); } return nullptr; }
static int start(){ Disp&D=Ds[0]; pthread_mutex_lock(&D.M);
  strict=msh_gpu::strictPresentation(msh_gpu::detect());
  for(int i=0;!D.started&&i<50;i++){
    Ds[0].c=&X; Ds[1].c=&X1;
    if(!up()||(!strict&&!fences())){ usleep(100000); continue; }
    u32 n=1; if(!open_screen(D,&n))break;
    if(n==2){ Ds[1].id=OUTER; if(open_screen(Ds[1]))run_screen(Ds[1]); }
    run_screen(D); pthread_t t; pthread_create(&t,0,beat,0); pthread_create(&t,0,plugs,0);
  }
  bool r=D.started; pthread_mutex_unlock(&D.M);
  if(!r)LOG(6,"no display: socket %{public}d, fences %{public}u",X.s,X.tl);
  return r?OK:FAIL;
}
#define DEV if((dev&&dev!=Ds[1].id)||!Ds[dev!=0].started)return BAD; Disp&D=Ds[dev!=0]; (void)D
#define LAY(i) if(!(i)||(i)>64||!D.L[i].used)return BAD; Layer&l=D.L[i]
struct Guard { Disp&D; explicit Guard(Disp&d):D(d){ pthread_mutex_lock(&D.M); } ~Guard(){ pthread_mutex_unlock(&D.M); } };
EXPORT int RegHotPlugCallback(hot_t cb,void*d){ if(start())return FAIL; if(cb){ cb(0,true,d); if(Ds[1].id==OUTER&&Ds[1].started)cb(OUTER,true,d); } hot=cb; hotd=d; there=false; ask(nullptr); return OK; }
EXPORT int RegRefreshCallback(void*,void*){ return OK; } EXPORT int RegHwcEventCallback(void*,void*){ return OK; } EXPORT int RegSeamlessChangeCallback(void*,void*){ return OK; } EXPORT int RegDisplayVBlankIdleCallback(void*,void*){ return OK; }
EXPORT int RegDisplayVBlankCallback(u32 dev,vblank_t cb,void*d){ DEV; pthread_mutex_lock(&VM); vb=cb; vbd=d; pthread_mutex_unlock(&VM); return OK; }
EXPORT int SetDisplayVsyncEnabled(u32 dev,bool on){ DEV; Guard g(D); D.vson=on; pthread_cond_broadcast(&D.CV); return OK; }
EXPORT int WaitForVBlank(u32 dev,u64*ns){ DEV; if(ns)*ns=now(); return OK; }
EXPORT int InitDisplay(u32 dev){ if(!dev&&start())return FAIL; DEV; return OK; } EXPORT int DeinitDisplay(u32 dev){ DEV; return OK; }
EXPORT int GetDisplayCapability(u32 dev,Cap&c){ DEV; c.type=dev!=MONITOR; c.phyw=(u32)(D.SW*254/(D.DPI*10)); c.phyh=(u32)(D.SH*254/(D.DPI*10)); c.layers=12; c.virt=0; c.wb=false; c.nprop=0; return OK; }
EXPORT int GetDisplaySupportedModes(u32 dev,Vec<Mode>&v){ DEV; v.resize(1); v.b[0]={D.SW,D.SH,(u32)D.HZ,0}; return OK; }
EXPORT int GetDisplaySupportedModesExt(u32 dev,Vec<ModeExt>&v){ DEV; v.resize(1); v.b[0]={D.SW,D.SH,(u32)D.HZ,0,0}; return OK; }
EXPORT int GetDisplayMode(u32 dev,u32&m){ DEV; m=0; return OK; } EXPORT int SetDisplayMode(u32 dev,u32 m){ DEV; return m?BAD:OK; }
EXPORT int SetDisplayModeAsync(u32 dev,u32 m,mode_t_ cb,void*d){ DEV; if(m)return BAD; if(cb)cb(0,now(),d); return OK; } EXPORT int GetDisplayVBlankPeriod(u32 dev,u64&p){ DEV; p=1000000000ull/D.HZ; return OK; }
EXPORT int GetDisplayPowerStatus(u32 dev,u32&s){ DEV; s=D.power; return OK; } EXPORT int SetDisplayPowerStatus(u32 dev,u32 s){ DEV; D.power=s; if(dev==MONITOR)return OK;
 DMsg m; memset(&m,0,D_HEAD); m.type=D_POWER; m.n=s; m.w=dev!=0; d_send(D.c->s,m,D_HEAD,nullptr,0); // the app then offers to wake it
 return OK; }
 EXPORT int GetPanelPowerStatus(u32 dev,u32&s){ DEV; s=0; return OK; }
EXPORT int GetDisplayBacklight(u32 dev,u32&v){ DEV; v=D.light; return OK; } EXPORT int SetDisplayBacklight(u32 dev,u32 v){ DEV; if(v!=D.light){ D.light=v; if(dev==MONITOR)return OK; DMsg m; memset(&m,0,D_HEAD); m.type=D_LIGHT; m.n=v; m.w=dev!=0; d_send(D.c->s,m,D_HEAD,nullptr,0); } return OK; }
EXPORT int GetDisplayProperty(u32 dev,u32,u64&v){ DEV; v=0; return UNSUPPORTED; } EXPORT int SetDisplayProperty(u32 dev,u32,u64){ DEV; return OK; } EXPORT int GetDisplayConnectionType(u32 dev,u32&t){ DEV; t=dev==MONITOR; return OK; } // 0: built in, 1: external
EXPORT int GetDisplaySupportedColorGamuts(u32 dev,Vec<int>&v){ DEV; v.resize(1); v.b[0]=4; return OK; } // sRGB
EXPORT int SetDisplayColorGamut(u32 dev,int){ DEV; return OK; } 
// HDR: HarmonyOS draws everything ordinary darker, so that there is room above it, and tells with every picture by how much (SDRBrightnessRatio). The app passes that on, and Android makes the white of the picture so much brighter than
// its own; what the panel cannot give is cut off at the top, never in what is ordinary.
struct HdrCap { u32 n; Vec<int> f; float most,average,least; }; struct Str { u8 b[24]; const char*c()const{ return b[0]&1?*(const char*const*)(b+16):(const char*)b+1; } }; // Str: libc++'s std::string, short ones inside
EXPORT int GetHDRCapabilityInfos(u32 dev,HdrCap&c){ DEV; if(dev==MONITOR){ c.f.resize(0); c.n=0; c.most=c.average=c.least=0; return OK; } static const int k[]={2,3,5}; c.f.resize(3); for(int i=0;i<3;i++)c.f.b[i]=k[i]; c.n=3; c.most=1600; c.average=600; c.least=0; return OK; } // HDR10, HLG, Vivid
EXPORT int GetSupportedLayerPerFrameParameterKey(Vec<Str>&v){ static const char k[]="SDRBrightnessRatio"; v.resize(1); memset(&v.b[0],0,24); v.b[0].b[0]=(u8)((sizeof k-1)*2); memcpy(v.b[0].b+1,k,sizeof k); return OK; }

EXPORT int GetDisplayClientTargetProperty(u32 dev,int&fmt,int&space){ DEV; fmt=12; space=0; return OK; }
EXPORT int SetDisplayClientCrop(u32 dev,const Rect&){ DEV; return OK; } EXPORT int SetDisplayClientDamage(u32 dev,const void*){ DEV; return OK; } EXPORT int SetDisplayPerFrameParameter(u32,...){ return OK; } EXPORT int SetDisplayConstraint(u32,...){ return OK; } EXPORT int SetDisplayActiveRegion(u32,...){ return OK; }
EXPORT int CreateLayer(u32 dev,const int*info,u32&id){ DEV; Guard g(D); for(u32 i=1;i<=64;i++)if(!D.L[i].used){ memset(&D.L[i],0,sizeof D.L[i]); D.L[i].used=true; D.L[i].fence=-1; D.L[i].type=DEVICE; D.L[i].alpha=255; D.L[i].blend=3; id=i; (void)info; return OK; } return FAIL; }
EXPORT int DestroyLayer(u32 dev,u32 i){ DEV; Guard g(D); LAY(i); if(l.fence>=0)close(l.fence); l.used=false; l.fence=-1; return OK; }
EXPORT int SetLayerBuffer(u32 dev,u32 i,const BufferHandle&h,int fence){ DEV; Guard g(D); LAY(i); if(l.fence>=0)close(l.fence); l.fence=fence; l.has=nb_from(&h,&l.nb); return OK; }
EXPORT int SetLayerCompositionType(u32 dev,u32 i,int t){ DEV; Guard g(D); LAY(i); l.type=t; return OK; }
EXPORT int SetLayerRegion(u32 dev,u32 i,const Rect&r){ DEV; Guard g(D); LAY(i); l.dst=r; return OK; } EXPORT int SetLayerCrop(u32 dev,u32 i,const Rect&r){ DEV; Guard g(D); LAY(i); l.crop=r; return OK; } EXPORT int SetLayerZorder(u32 dev,u32 i,u32 z){ DEV; Guard g(D); LAY(i); l.z=z; return OK; }
struct Alpha{ bool global,pixel; u8 a0,a1,g; }; EXPORT int SetLayerAlpha(u32 dev,u32 i,const Alpha&a){ DEV; Guard g(D); LAY(i); l.alpha=a.global?a.g:255; return OK; } EXPORT int SetLayerBlendType(u32 dev,u32 i,int b){ DEV; Guard g(D); LAY(i); l.blend=(u32)b; return OK; } EXPORT int SetLayerColor(u32 dev,u32 i,const u32&c){ DEV; Guard g(D); LAY(i); memcpy(&l.color,&c,4); return OK; } EXPORT int SetLayerTransformMode(u32 dev,u32 i,int t){ DEV; Guard g(D); LAY(i); l.tr=t; return OK; }
#define ACCEPT(n) EXPORT int n(u32 dev,u32 i,...){ DEV; Guard g(D); LAY(i); (void)l; return OK; }
ACCEPT(SetLayerVisibleRegion) ACCEPT(SetLayerDirtyRegion)  ACCEPT(SetLayerMaskInfo) ACCEPT(SetLayerPreMulti)  ACCEPT(SetLayerCompression) ACCEPT(SetLayerColorKey) ACCEPT(SetLayerPalette)
EXPORT int SetLayerPerFrameParameter(u32 dev,u32 i,const Str&key,const Vec<u8>&v){ DEV; Guard g(D); LAY(i); float r; if(strcmp(key.c(),"SDRBrightnessRatio")||v.size()<4)return OK; memcpy(&r,v.b,4); float o=r>.05f&&r<.999f?1/r:0; if(o!=l.over){ static u32 said; if(said++<40)LOG(5,"layer %{public}u: white %{public}d%% above",i,(int)((o?o-1:0)*100)); } l.over=o; return OK; }
EXPORT int SetDisplayClientBuffer(u32 dev,const BufferHandle&h,int fence){ DEV; Guard g(D); if(D.fbfence>=0)close(D.fbfence); D.fbfence=fence; D.hasfb=nb_from(&h,&D.fb); return OK; }
static bool shows(const NB&n){ return d_screen(n.fmt,n.usage); }
static bool full(const Disp&D,const Layer&l){ return !l.dst.x&&!l.dst.y&&l.dst.w==D.SW&&l.dst.h==D.SH&&(!l.crop.w||(!l.crop.x&&!l.crop.y&&l.crop.w==(int)l.nb.w&&l.crop.h==(int)l.nb.h)); }
EXPORT int PrepareDisplayLayers(u32 dev,bool&flush){ DEV; Guard g(D); D.nstack=0; bool ok=true; for(u32 i=1;i<=64&&ok;i++){ Layer&l=D.L[i]; if(!l.used||(l.type==DEVICE&&!l.has))continue; bool plain=l.type==7; if(l.type==CLIENT||l.type==5||l.type==6||l.tr>3||(!plain&&(!l.has||!shows(l.nb)))||D.nstack==MAXL){ ok=false; break; } u32 k=D.nstack++; while(k&&D.L[D.stack[k-1]].z>l.z){ D.stack[k]=D.stack[k-1]; k--; } D.stack[k]=i; }
  if(!D.nstack)ok=false; if(!ok)D.nstack=0; u64 h=ok; for(u32 i=1;i<=64;i++)if(D.L[i].used){ Layer&l=D.L[i]; h=h*1000003+(u64)(l.type*64+l.has*32+l.tr)*131+l.nb.fmt+l.z*977+(u64)l.dst.w*7+(u64)l.dst.h; } if(h!=D.sig){ D.sig=h; static int said; if(said++<60)for(u32 i=1;i<=64;i++)if(D.L[i].used){ Layer&l=D.L[i]; LOG(5,"%{public}s layer %{public}u z %{public}u type %{public}d fmt %{public}u buf %{public}ux%{public}u at %{public}d,%{public}d %{public}dx%{public}d crop %{public}dx%{public}d turn %{public}d alpha %{public}u blend %{public}u has %{public}d",ok?"mac":"guest",i,l.z,l.type,l.nb.fmt,l.nb.w,l.nb.h,l.dst.x,l.dst.y,l.dst.w,l.dst.h,l.crop.w,l.crop.h,l.tr,l.alpha,l.blend,l.has); } }
  D.use_layer=ok; D.shown=0; if(ok&&D.nstack==1){ Layer&l=D.L[D.stack[0]]; if(l.type!=7&&!l.tr&&full(D,l)&&l.alpha==255&&(l.nb.fmt<24||l.nb.fmt==34||l.nb.fmt==39)){ D.shown=D.stack[0]; D.nstack=0; } } for(u32 i=1;i<=64;i++)D.L[i].wanted_client=D.L[i].used&&!ok&&D.L[i].type!=CLIENT; flush=!ok; return OK; }
EXPORT int GetDisplayCompChange(u32 dev,Vec<u32>&ids,Vec<int>&types){ DEV; Guard g(D); u32 n=0; for(u32 i=1;i<=64;i++)n+=D.L[i].wanted_client; ids.resize(n); types.resize(n); n=0; for(u32 i=1;i<=64;i++)if(D.L[i].wanted_client){ ids.b[n]=i; types.b[n++]=CLIENT; } return OK; }
EXPORT int Commit(u32 dev,int&fence){ DEV; fence=-1; pthread_mutex_lock(&D.M); Frame f={}; f.fence=-1; if(D.use_layer&&D.nstack){ for(u32 i=0;i<D.nstack;i++){ Layer&l=D.L[D.stack[i]]; PL&p=f.l[f.n]; if(!l.used)continue; p.nb=l.nb; p.dst[0]=l.dst.x; p.dst[1]=l.dst.y; p.dst[2]=l.dst.w; p.dst[3]=l.dst.h; p.crop[0]=l.crop.x; p.crop[1]=l.crop.y; p.crop[2]=l.crop.w?l.crop.w:(int)l.nb.w; p.crop[3]=l.crop.h?l.crop.h:(int)l.nb.h; p.alpha=l.alpha; p.blend=l.blend; p.flags=(l.type==7)|((u32)l.tr&3)<<2; p.color=l.color; f.over[f.n]=l.over; f.fences[f.n++]=l.fence; l.fence=-1; } if(f.n)f.nb=f.l[0].nb; else { pthread_mutex_unlock(&D.M); return OK; } }
  else if(D.use_layer&&D.shown&&D.L[D.shown].used&&D.L[D.shown].has){ f.nb=D.L[D.shown].nb; f.over[0]=D.L[D.shown].over; f.fence=D.L[D.shown].fence; D.L[D.shown].fence=-1; } else if(D.hasfb){ f.nb=D.fb; for(u32 i=1;i<=64;i++)if(D.L[i].used&&D.L[i].over>f.over[0])f.over[0]=D.L[i].over; f.fence=D.fbfence; D.fbfence=-1; } else { pthread_mutex_unlock(&D.M); return OK; }
  while(D.qh-D.qt==16)pthread_cond_wait(&D.CV,&D.M); f.seq=++D.c->submits; D.Qf[D.qh++&15]=f; if(!D.frames++)LOG(5,"first frame %{public}ux%{public}u format %{public}u",f.nb.w,f.nb.h,f.nb.fmt); pthread_cond_broadcast(&D.CV);
  if(strict){ bool ok=ticket(D,f.seq,fence); pthread_mutex_unlock(&D.M); return ok?OK:FAIL; }
  fence=hand(D,f.seq); pthread_mutex_unlock(&D.M); return OK; }
// the buffer shown before is free once the frame of the latest commit is on the screen
EXPORT int GetDisplayReleaseFence(u32 dev,Vec<u32>&ids,Vec<int>&fds){ DEV; pthread_mutex_lock(&D.M); u32 n=0,k[64]; for(u32 i=1;i<=64;i++)if(D.L[i].used&&D.L[i].has)k[n++]=i; u64 s=D.c->submits; ids.resize(n); fds.resize(n);
  if(strict){
    bool ok=true;
    for(u32 i=0;i<n;i++){ ids.b[i]=k[i]; fds.b[i]=-1; if(ok)ok=ticket(D,s,fds.b[i]); }
    pthread_mutex_unlock(&D.M); return ok?OK:FAIL;
  }
  for(u32 i=0;i<n;i++){ ids.b[i]=k[i]; fds.b[i]=hand(D,s); } pthread_mutex_unlock(&D.M); return OK; }
// What a monitor says of itself (EDID): HarmonyOS remembers by the serial number whether the screen extends the desktop or repeats it, and where it stands.
EXPORT int GetDisplayIdentificationData(u32 dev,u8&port,Vec<u8>&v){ DEV; if(dev!=MONITOR)return UNSUPPORTED; port=1; v.resize(128); u8*e=v.b; memset(e,0,128); memset(e+1,255,6); const u32 mm=(u32)D.SW*254/((u32)D.DPI*10),mh=(u32)D.SH*254/((u32)D.DPI*10);
  e[8]=0x36; e[9]=0x68; e[10]=1; e[12]=1; e[16]=1; e[17]=36; e[18]=1; e[19]=4; e[20]=0xa5; e[21]=(u8)(mm/10); e[22]=(u8)(mh/10); e[23]=120; e[24]=2; static const u8 rgb[]={0xee,0x91,0xa3,0x54,0x4c,0x99,0x26,0x0f,0x50,0x54}; memcpy(e+25,rgb,10); for(int i=38;i<54;i++)e[i]=1; // sRGB's colours, no standard timings
  const u32 hb=160,vb=40,w=(u32)D.SW,h=(u32)D.SH; u64 clk=(u64)(w+hb)*(h+vb)*(u32)D.HZ/10000; if(clk>65535)clk=65535; u8*t=e+54; t[0]=(u8)clk; t[1]=(u8)(clk>>8); t[2]=(u8)w; t[3]=(u8)hb; t[4]=(u8)((w>>8&15)<<4|hb>>8); t[5]=(u8)h; t[6]=(u8)vb; t[7]=(u8)((h>>8&15)<<4|vb>>8); t[8]=48; t[9]=32; t[10]=3<<4|5; t[12]=(u8)mm; t[13]=(u8)mh; t[14]=(u8)((mm>>8&15)<<4|(mh>>8&15)); t[17]=0x1a;
  auto text=[&](int at,u8 kind,const char*x){ u8*q=e+at; q[3]=kind; int i=0; for(;x[i]&&i<13;i++)q[5+i]=(u8)x[i]; if(i<13)q[5+i++]=10; for(;i<13;i++)q[5+i]=32; }; text(72,0xfc,"Android"); text(90,0xff,"MSH00001"); e[111]=0x10; u8 sum=0; for(int i=0;i<127;i++)sum=(u8)(sum+e[i]); e[127]=(u8)-sum; return OK; }
#define NOPE(n) EXPORT int n(...){ return UNSUPPORTED; }
NOPE(CreateVirtualDisplay) NOPE(DestroyVirtualDisplay) NOPE(SetVirtualDisplayBuffer) NOPE(FastPresent) NOPE(GetDisplayVCPFeature) NOPE(SetDisplayVCPFeature) NOPE(GetHardwareCursorStats) NOPE(EnableHardwareCursorStats) NOPE(UpdateHardwareCursor) NOPE(SetTunnelLayerBuffer) NOPE(SetTunnelLayerId) NOPE(SetTunnelLayerPosition) NOPE(SetTunnelLayerProperty) NOPE(CommitTunnelLayer) NOPE(SetDisplayOverlayResolution) NOPE(GetLayerColor) NOPE(GetLayerAlpha) NOPE(GetLayerSize) NOPE(GetLayerColorKey) NOPE(GetLayerPalette) NOPE(GetLayerCompression) NOPE(SetLayerReadback) NOPE(InvokeLayerCmd) NOPE(GetDumpInfo) NOPE(UpdateConfig)
