// msh_follow: does in HarmonyOS what a person would do there after Android's connection has changed. A service of init.msh.cfg, because only those have the permissions.
// Wi-Fi: Android has gone to a network HarmonyOS has never seen: it is made known and joined (drivers/wifi says yes to the one Android is on). Each change is acted on once, so what is switched off in HarmonyOS stays off.
// SIM: mobile data belongs to the card that Android uses for it.
// Brightness: the one of Android.
// Turning: HarmonyOS' own lock is told to the app of a tablet, which has made the file for it (1: shut, 0: open).
#include <dlfcn.h>
#include <fcntl.h>
#include <net/if.h>
#include <pthread.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/inotify.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>
/// As in HarmonyOS' wifi_device_config.h, with room for what newer versions add.
typedef struct { char ssid[33]; unsigned char bssid[6]; int bssidType; char key[65]; int security,id; unsigned freq; int wapi,ipType; unsigned ip[5]; int hidden; char more[2048]; } Wifi;
static int value(const char*file,const char*k,char*o,int n){ char b[1200]; int f=open(file,O_RDONLY|O_CLOEXEC); if(f<0)return 0; long l=read(f,b,sizeof b-1); close(f); if(l<=0)return 0; b[l]=0; size_t kl=strlen(k); for(char*p=b;p&&*p;p=strchr(p,'\n'),p=p?p+1:p)if(!strncmp(p,k,kl)&&p[kl]=='='){ p+=kl+1; int i=(int)strcspn(p,"\n"); if(i>=n)i=n-1; memcpy(o,p,i); o[i]=0; return 1; } return 0; }
static void*lib(const char*n){ char p[120]; void*l=dlopen(n,RTLD_NOW); if(!l){ snprintf(p,120,"/system/lib64/platformsdk/%s",n); l=dlopen(p,RTLD_NOW); } if(!l)printf("msh_follow: %s\n",dlerror()); return l; }
static int linked(void){ struct ifreq r={0}; strcpy(r.ifr_name,"wlan0"); int s=socket(AF_INET,SOCK_DGRAM|SOCK_CLOEXEC,0),e=ioctl(s,SIOCGIFFLAGS,&r); close(s); return !e&&(r.ifr_flags&IFF_RUNNING); }
static int join(const char*ssid){ static int(*add)(const void*,int*),(*to)(int); if(!add){ void*l=lib("libwifi_sdk.z.so"); if(!l)return -1; add=(int(*)(const void*,int*))dlsym(l,"AddDeviceConfig"); to=(int(*)(int))dlsym(l,"ConnectTo"); if(!add||!to){ add=0; return -1; } }
  static Wifi w; memset(&w,0,sizeof w); strncpy(w.ssid,ssid,32); char t[24]="2"; value("/dev/msh/wifi","security",t,24); int s=atoi(t); w.security=s==0?0:s==4?3:s==6?6:2; if(s!=0&&s!=6)strcpy(w.key,"msh-no-password"); w.ipType=1; w.id=-1; int id=-1,e=add(&w,&id); if(!e)e=to(id); printf("msh_follow: a new Wi-Fi network: %d (as number %d)\n",e,id); fflush(stdout); return e; }
static int data(int slot){ static long me[256]; static int(*set)(void*,int); if(!set){ void*l=lib("libtel_cellular_data_api.z.so"); if(!l)return -1; void(*make)(void*)=(void(*)(void*))dlsym(l,"_ZN4OHOS9Telephony18CellularDataClientC1Ev"); /* no such thing in a version: its fields start as zeros */ set=(int(*)(void*,int))dlsym(l,"_ZN4OHOS9Telephony18CellularDataClient28SetDefaultCellularDataSlotIdEi"); if(!set)return -1; if(make)make(me); } int e=set(me,slot); printf("msh_follow: mobile data on card %d: %d\n",slot+1,e); fflush(stdout); return e; }
static int bright(unsigned n){ static long me[256]; static _Bool(*set)(void*,unsigned,unsigned,_Bool); if(!set){ void*l=lib("libdisplaymgr.z.so"); if(!l)return -1; void(*make)(void*)=(void(*)(void*))dlsym(l,"_ZN4OHOS15DisplayPowerMgr21DisplayPowerMgrClientC1Ev"); _Bool(*f)(void*,unsigned,unsigned,_Bool)=(_Bool(*)(void*,unsigned,unsigned,_Bool))dlsym(l,"_ZN4OHOS15DisplayPowerMgr21DisplayPowerMgrClient13SetBrightnessEjjb"); if(!make||!f){ printf("msh_follow: no way to set the brightness\n"); return -1; } make(me); set=f; } return set(me,n,0,0); }
static void*light(void*x){ const char*p="/dev/msh/brightness"; int in=inotify_init1(IN_CLOEXEC),had=0,no=0; while(inotify_add_watch(in,p,IN_CLOSE_WRITE)<0)sleep(2);
  for(;;){ char b[8]; int f=open(p,O_RDONLY|O_CLOEXEC); long l=f<0?-1:read(f,b,7); if(f>=0)close(f); int n=l>0?(b[l]=0,atoi(b)):0; if(n>0&&n!=had){ int e=bright((unsigned)n); if(e<0)return 0; if(!e){ if(++no%30==1)printf("msh_follow: the brightness is not taken yet\n"); sleep(1); continue; } if(!had)printf("msh_follow: brightness %d\n",n); had=n; no=0; }
    struct inotify_event e; if(read(in,&e,sizeof e)<=0)sleep(1); } }
static void*turning(void*x){ int f=open("/dev/msh/orientationlock",O_RDWR|O_CLOEXEC); if(f<0)return 0; void*l=lib("libdm.z.so"); if(!l)return 0;
  void*(*get)(void)=(void*(*)(void))dlsym(l,"_ZN4OHOS5Rosen13ScreenManager11GetInstanceEv"); int(*is)(void*,_Bool*)=(int(*)(void*,_Bool*))dlsym(l,"_ZN4OHOS5Rosen13ScreenManager22IsScreenRotationLockedERb"); if(!get||!is){ printf("msh_follow: no way to ask for the turning\n"); return 0; }
  for(void*me=get();;usleep(500000)){ _Bool shut=1; if(is(me,&shut))continue; char now=shut?'1':'0',had=0; if(pread(f,&had,1,0)==1&&had==now)continue; /* the app empties it when it starts anew */ if(pwrite(f,&now,1,0)==1)printf("msh_follow: turning is %s\n",shut?"locked":"free"); } }
// wifi_hotspot_config.h, with room for fields added by newer firmware.
typedef struct {
  char ssid[33]; int security,band,channel; char key[65],ip[16];
  int clients,lease,width; char more[1024];
} ApConfig;
// Hotspot.config in shared. Only the socket address is written to /dev/msh.
typedef struct { unsigned char band,security; char ssid[33],key[65]; } ApProfile;
_Static_assert(sizeof(ApProfile)==100,"Hotspot.config message size");
static void clear_secret(void*p,size_t n){ volatile unsigned char*b=p; while(n--)*b++=0; }
static int matches(const ApConfig*c,const ApProfile*p){
  return c->band==p->band&&c->security==p->security&&!strncmp(c->ssid,p->ssid,sizeof c->ssid)&&!strncmp(c->key,p->key,sizeof c->key);
}
static int apply_profile(ApConfig*c,const ApProfile*p,int(*active)(void),int(*get)(ApConfig*),int(*set)(const ApConfig*)){
  if((p->band!=1&&p->band!=2)||!p->ssid[0]||p->ssid[32]||p->key[64])return 2;
  size_t n=strlen(p->key);
  if(p->security==0 ? n!=0 : (p->security!=2||n<8||n>63))return 2;
  if(!get||!set||get(c))return 3;
  if(matches(c,p))return 0;
  // A live guest must get a local-only stop acknowledged before applying.
  if(active()!=0)return 4;
  memcpy(c->ssid,p->ssid,sizeof c->ssid);
  memcpy(c->key,p->key,sizeof c->key);
  c->security=p->security;
  if(c->band!=p->band){ c->band=p->band; c->channel=0; }
  if(set(c))return 5;
  memset(c,0,sizeof *c);
  return !get(c)&&matches(c,p)?1:6;
}
// The marker is only for discovery. Before handing out a guest password, pin
// the peer to the app that already serves this run's display (protocol/disp.h).
static int app_peer(int s){
  typedef struct { int pid; unsigned uid,gid; } Peer;
  static Peer app;
  Peer caller={0}; socklen_t len=sizeof caller;
  if(getsockopt(s,SOL_SOCKET,SO_PEERCRED,&caller,&len)||caller.pid<=0)return 0;
  if(!app.pid){
    struct sockaddr_un a={.sun_family=AF_UNIX,.sun_path="/dev/unix/socket/mshdisp"};
    int d=socket(AF_UNIX,SOCK_SEQPACKET|SOCK_CLOEXEC|SOCK_NONBLOCK,0);
    if(d<0)return 0;
    int ok=!connect(d,(struct sockaddr*)&a,offsetof(struct sockaddr_un,sun_path)+strlen(a.sun_path)+1)&&
           !getsockopt(d,SOL_SOCKET,SO_PEERCRED,&app,&len);
    close(d);
    if(!ok)return 0;
  }
  return caller.pid==app.pid&&caller.uid==app.uid;
}
// 0: retry, 1: matched, 2: Android has authorised a guest-only restart.
static int exchange_profile(int s,void*wifi,int(*active)(void),unsigned request){
  int ok=0;
  int(*get)(ApConfig*)=dlsym(wifi,"GetHotspotConfig");
  int(*set)(const ApConfig*)=dlsym(wifi,"SetHotspotConfig");
  ApConfig c={.clients=8};
  ApProfile guest={0},host={0};
  if(!get||!set||get(&c))goto done;
  guest.band=c.band==1||c.band==2?c.band:0;
  guest.security=c.security==0||c.security==2?c.security:255;
  size_t n=strnlen(c.ssid,sizeof c.ssid),k=strnlen(c.key,sizeof c.key);
  if(n>=sizeof c.ssid||k>=sizeof c.key)goto done;
  memcpy(guest.ssid,c.ssid,n);
  memcpy(guest.key,c.key,k);
  unsigned seq=__builtin_bswap32(request);
  if(send(s,&seq,sizeof seq,MSG_NOSIGNAL)!=sizeof seq||
     send(s,&guest,sizeof guest,MSG_NOSIGNAL)!=sizeof guest||
     recv(s,&host,sizeof host,MSG_WAITALL)!=sizeof host)goto done;
  // An edit may have landed during the Android call. Do not erase it with
  // an answer to an earlier request.
  if(get(&c))goto done;
  unsigned char result=7;
  if(matches(&c,&guest)||matches(&c,&host)||guest.band==0||guest.security==255)
    result=apply_profile(&c,&host,active,get,set);
  if(send(s,&result,1,MSG_NOSIGNAL)!=1)goto done;
  if(result<=1)ok=1;
  if(result==4){
    unsigned char allow=0;
    if(recv(s,&allow,1,0)==1&&allow==1)ok=2;
  }
done:
  clear_secret(&c,sizeof c);
  clear_secret(&host,sizeof host);
  clear_secret(&guest,sizeof guest);
  return ok;
}
static int profile(void*wifi,int(*active)(void),unsigned request){
  char name[64];
  if(!value("/dev/msh/hotspot_config","sync",name,sizeof name))return 0;
  char*end; long host=strtol(name,&end,10);
  if(host<=0||*end!='.'||strlen(end+1)!=36)return 0;
  int s=socket(AF_UNIX,SOCK_STREAM|SOCK_CLOEXEC,0);
  if(s<0)return 0;
  struct sockaddr_un a={.sun_family=AF_UNIX};
  memcpy(a.sun_path+1,name,strlen(name));
  struct timeval timeout={2,0};
  int ready=!setsockopt(s,SOL_SOCKET,SO_RCVTIMEO,&timeout,sizeof timeout)&&
      !setsockopt(s,SOL_SOCKET,SO_SNDTIMEO,&timeout,sizeof timeout)&&
      !connect(s,(struct sockaddr*)&a,offsetof(struct sockaddr_un,sun_path)+1+strlen(name))&&
      app_peer(s);
  int ok=ready?exchange_profile(s,wifi,active,request):0;
  close(s);
  return ok;
}
// Read the optional request together with the AP state. Only the first line
// identifies an on/off transition. Old hosts send just that line.
static unsigned hotspot_state(char b[40]){
  char buf[96]; b[0]=0;
  int fd=open("/dev/msh/hotspot",O_RDONLY|O_CLOEXEC);
  if(fd<0)return 0;
  long n=read(fd,buf,sizeof buf-1); close(fd);
  if(n<=0)return 0;
  buf[n]=0;
  unsigned refresh=0;
  sscanf(buf,"on=%39[^\n]\nrefresh=%u",b,&refresh);
  return refresh;
}
// Watch the directory: the Wi-Fi service can rename a temporary file over
// the old one. Never read the credentials from disk.
typedef struct { int fd,retries; unsigned request; long long due; } ProfileWatch;
static void stop_watch(ProfileWatch*w){
  if(w->fd>=0)close(w->fd);
  *w=(ProfileWatch){.fd=-1};
}
static int changed(ProfileWatch*w){
  _Alignas(struct inotify_event) char buf[4096];
  long n=read(w->fd,buf,sizeof buf);
  int dirty=0;
  for(long i=0;i<n;){
    struct inotify_event*e=(struct inotify_event*)(buf+i);
    i+=sizeof *e+e->len;
    if(e->mask&IN_IGNORED){ close(w->fd); w->fd=-1; return 1; }
    if((e->mask&IN_Q_OVERFLOW)||(e->len&&!strcmp(e->name,"hotspot_config.conf")))dirty=1;
  }
  return dirty;
}
static int check_profile(ProfileWatch*w,unsigned request,int edge,void*wifi,int(*active)(void)){
  if(!request){ stop_watch(w); return 0; }
  int update=request!=w->request||edge;
  w->request=request;
  if(w->fd>=0&&changed(w))update=1;
  struct timespec t;
  clock_gettime(CLOCK_MONOTONIC,&t);
  long long now=t.tv_sec*1000LL+t.tv_nsec/1000000;
  if(!update&&now<w->due)return 0;
  if(w->fd<0){
    int fd=inotify_init1(IN_NONBLOCK|IN_CLOEXEC);
    if(fd>=0&&inotify_add_watch(fd,"/data/service/el1/public/wifi",IN_CLOSE_WRITE|IN_MOVED_TO)<0){
      close(fd); fd=-1;
    }
    w->fd=fd;
  }
  // Keep the last accepted revision through a restart. Read both sides even
  // while sharing, but write Android only after its radio has stopped.
  if(update)w->retries=3;
  w->due=now+60000;
  int result=profile(wifi,active,request);
  if(!result&&w->retries>0){ w->retries--; w->due=now+400; }
  return result?result:-1;
}
// Only act on edges originating from Android. An acknowledgement of the guest's
// own request can arrive while HarmonyOS still reports its previous state.
static void*hotspot(void*x){
  char last[40]="",b[40],resume[40]="";
  int attempts=0;
  void*l=NULL; ProfileWatch watch={.fd=-1};
  int(*active)(void)=NULL,(*enable)(void)=NULL,(*disable)(void)=NULL;
  sleep(9);
  for(;;usleep(450000)){
    unsigned request=hotspot_state(b);
    if(!b[0]){ stop_watch(&watch); last[0]=resume[0]=0; continue; }
    if(!active){
      l=lib("libwifi_sdk.z.so"); if(!l)return NULL;
      active=dlsym(l,"IsHotspotActive");enable=dlsym(l,"EnableHotspot");disable=dlsym(l,"DisableHotspot");
      if(!active||!enable||!disable)return NULL;
    }
    if(!request||strcmp(b,resume)||attempts<=0)resume[0]=0;
    if(resume[0]){
      attempts--;
      if(active()!=0)continue;
      watch.due=0;
    }
    int result=check_profile(&watch,request,strcmp(last,b),l,active);
    if(result){
      char now[40];
      if(hotspot_state(now)!=request||strcmp(now,b))continue;
      if(result==2&&b[0]=='1'&&active()==1){
        // Android is already running on the new profile. Its one-shot
        // acknowledgement keeps this stop local to the guest.
        strcpy(last,b);
        if(!disable()){ strcpy(resume,b); attempts=8; }
        continue;
      }
    }
    if(resume[0]&&result!=1)continue;
    if(!resume[0]&&!strcmp(last,b))continue;
    int restart=resume[0]!=0;
    resume[0]=0;
    strcpy(last,b);
    if(!restart&&strncmp(b,"0 host ",7)&&strncmp(b,"1 host ",7))continue;
    int on=b[0]=='1',state=active();
    if(state==on)continue;
    // After a rollback the service may still be stopping. Check the same
    // Android snapshot again before starting it, and never override a new one.
    if(on){
      usleep(400000);
      if(!value("/dev/msh/hotspot","on",b,sizeof b)||strcmp(last,b)||active()==1)continue;
    }
    int err=on?enable():disable();
    printf("msh_follow: hotspot %d from %d result %d\n",on,state,err);
  }
}
int main(void){ pthread_t t;  char seen[40]="",now[40],b[8]; int quiet=0,slot=-1,tries=0,asked=0; freopen("/dev/kmsg","w",stdout); setvbuf(stdout,0,_IOLBF,0); pthread_create(&t,0,light,0); pthread_create(&t,0,turning,0); pthread_create(&t,0,hotspot,0);
  for(int t=0;;t++,sleep(2)){ if(t>12){ /* at the start HarmonyOS joins by itself what the app has written into its list */ if(!value("/dev/msh/wifi","ssid",now,40))now[0]=0; if(strcmp(now,seen)){ strcpy(seen,now); quiet=tries=0; } else if(now[0]&&tries<3){ if(linked())tries=3; else if(++quiet>=4){ quiet=0; tries=join(now)?tries+1:3; } } }
    int k=value("/dev/msh/sim1","data",b,8)&&*b=='1'; if(k!=slot&&value("/dev/msh/sim","data",b,8)&&(!data(k)||++asked==15)){ slot=k; asked=0; } // the telephony service comes up later than this; a version without a place for cards never answers
  } }
