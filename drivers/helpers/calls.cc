// msh_calls: tells Droidmony of a call that rings in HarmonyOS, so that Android can show it (app: Calls.kt), and takes or declines it. A service of init.msh.cfg, because only those have the permission.
// A call that rings is a file in /dev/msh/calls, named after its number in HarmonyOS: lines "name=value" (shared: Call.kt); beside it "N.face", the caller's picture, if the app gave one: width, height, format, and the points (as in notes.cc). It goes when it no longer rings. In /dev/msh/calls/do the app asks: "answer-N", "reject-N".
#include <dirent.h>
#include <dlfcn.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/inotify.h>
#include <sys/stat.h>
#include <unistd.h>
#define DIR_ "/dev/msh/calls"
#define NS "_ZN4OHOS9Telephony17CallManagerClient"

// HarmonyOS' string, and what it says of a call: the same places in 7.0.0.107, 7.0.0.130 and the computer's
struct Str { union { struct { unsigned long cap,len; char*p; } l; struct { unsigned char n; char s[23]; } s; }; const char*c()const{ return s.n&1?l.p:s.s; } };
struct Call { char number[256],app[101]; char a[3]; int account,video; long start; bool emergency; char b[3]; int type,c,id,state; char d[0x1e8-0x18c]; Str name; unsigned char*face[3]; char e[0x248-0x218]; Str of; };
static_assert(__builtin_offsetof(Call,app)==0x100&&__builtin_offsetof(Call,video)==0x16c&&__builtin_offsetof(Call,type)==0x17c&&__builtin_offsetof(Call,id)==0x184&&__builtin_offsetof(Call,state)==0x188&&__builtin_offsetof(Call,name)==0x1e8&&__builtin_offsetof(Call,face)==0x200&&__builtin_offsetof(Call,of)==0x248);
enum { INCOMING=4, WAITING=5, VOIP=4, SEND=1, BOTH=3, SERVICE=4005, DETAILS=2, SLOTS=48 };

static int(*reg)(void*,void**),(*take)(void*,int,int,bool),(*decline)(void*,int,bool,Str*); static void(*init)(void*,int); alignas(16) static char client[256]; // the client's functions use one common object of their own, this one only remembers that it was made ready
static struct { int id,video; } ring[8]; static pthread_mutex_t M=PTHREAD_MUTEX_INITIALIZER;

static void line(FILE*f,const char*k,const char*c){ if(!*c)return; fprintf(f,"%s=",k); for(int n=0;*c&&n<500;c++,n++)if((unsigned char)*c>=32)fputc(*c,f); fputc('\n',f); }
/// The app's PixelMap of the caller comes packed; HarmonyOS unpacks it.
static bool face(const Call*c,const char*p){ if(!c->face[0]||c->face[1]<=c->face[0])return false; static void*l=dlopen("/system/lib64/platformsdk/libimage_native.z.so",RTLD_NOW); if(!l)return false; auto f=[&](const char*n){ char s[90]; snprintf(s,sizeof s,"_ZN4OHOS5Media8PixelMap%s",n); return dlsym(l,s); }; typedef int(*Number)(void*);
  static auto open=(void*(*)(const void*))f("9DecodeTlvERNSt3__h6vectorIhNS2_9allocatorIhEEEE"); static auto drop=(void(*)(void*))f("D0Ev"); static auto w=(Number)f("8GetWidthEv"),h=(Number)f("9GetHeightEv"),b=(Number)f("11GetRowBytesEv"),format=(Number)f("14GetPixelFormatEv"); static auto at=(const char*(*)(void*))f("9GetPixelsEv"); if(!open||!drop||!w||!h||!b||!format||!at)return false;
  void*m=open(c->face); if(!m)return false; const int x=w(m),y=h(m),z=b(m),k=format(m); const char*d=at(m); bool ok=d&&x>0&&y>0&&x<=2048&&y<=2048&&z>=x*4&&(k==3||k==4); if(ok){ char t[90]; snprintf(t,sizeof t,"%s.new",p); FILE*o=fopen(t,"w"); ok=o; if(o){ int n[3]={x,y,k}; ok=fwrite(n,sizeof n,1,o)==1; for(int i=0;i<y&&ok;i++)ok=fwrite(d+(long)i*z,(size_t)x*4,1,o)==1; if(fclose(o))ok=false; if(!ok||rename(t,p)){ unlink(t); ok=false; } } } drop(m); return ok; }
static int details(void*,const Call*c){ const bool rings=c->state==INCOMING||c->state==WAITING; char p[80],q[84],s[90]; snprintf(p,sizeof p,DIR_"/%d",c->id); snprintf(s,sizeof s,"%s.face",p); snprintf(q,sizeof q,"%s.new",p); bool had=false; pthread_mutex_lock(&M); int at=-1; for(int i=0;i<8;i++){ if(ring[i].id==c->id+1){ at=i; had=true; break; } if(!ring[i].id&&at<0)at=i; } if(at>=0)ring[at]={rings?c->id+1:0,c->video}; pthread_mutex_unlock(&M);
  if(!rings){ if(had){ unlink(p); unlink(s); } return 0; } if(!had)face(c,s); FILE*f=fopen(q,"w"); if(!f)return 0; const bool voip=c->type==VOIP; line(f,"app",voip&&*c->of.c()?c->of.c():c->app); line(f,"name",voip?c->name.c():""); line(f,"number",c->number); fprintf(f,"video=%d\n",c->video==SEND||c->video==BOTH); if(!fclose(f))rename(q,p); else unlink(q); return 0; }
static int nothing(){ return 0; }
static void*table[SLOTS]; static void*me=table;

static bool ready(){ void*l=dlopen("/system/lib64/platformsdk/libtel_call_manager_api.z.so",RTLD_NOW); if(!l){ printf("msh_calls: %s\n",dlerror()); return false; } bool ok=true; auto f=[&](auto&to,const char*n){ *(void**)&to=dlsym(l,n); if(!to){ printf("msh_calls: no %s\n",n); ok=false; } };
  f(init,NS "4InitEi"); f(reg,NS "16RegisterCallBackENSt3__h10unique_ptrINS0_19CallManagerCallbackENS2_14default_deleteIS4_EEEE"); f(take,NS "10AnswerCallEiib"); f(decline,NS "10RejectCallEibNSt3__h12basic_stringIDsNS2_11char_traitsIDsEENS2_9allocatorIDsEEEE"); for(void*&s:table)s=(void*)nothing; table[DETAILS]=(void*)details; return ok; }
static void act(const char*n){ const bool yes=!strncmp(n,"answer-",7); if(!yes&&strncmp(n,"reject-",7))return; const int id=atoi(n+7); int video=-1; pthread_mutex_lock(&M); for(auto&r:ring)if(r.id==id+1)video=r.video; pthread_mutex_unlock(&M); if(video<0)return; Str none; memset(&none,0,sizeof none); int e=yes?take(client,id,video,false):decline(client,id,false,&none); if(e)printf("msh_calls: %s: %d\n",yes?"answer":"reject",e); }

int main(){ freopen("/dev/kmsg","w",stdout); setvbuf(stdout,nullptr,_IOLBF,0); umask(077); mkdir(DIR_,0700); mkdir(DIR_"/do",0700); if(DIR*o=opendir(DIR_)){ while(dirent*e=readdir(o))if(e->d_type==DT_REG){ char p[340]; snprintf(p,sizeof p,DIR_"/%s",e->d_name); unlink(p); } closedir(o); } if(!ready())for(;;)pause();
  int in=inotify_init1(IN_CLOEXEC); inotify_add_watch(in,DIR_"/do",IN_CREATE|IN_MOVED_TO);
  for(int had=0;;sleep(1)){ memset(client,0,sizeof client); /* it takes itself for ready even when the service was not there yet */ init(client,SERVICE); void*mine=&me; int e=reg(client,&mine); if(!e)break; if(e!=had)printf("msh_calls: not yet: %d\n",had=e); } printf("msh_calls: at work\n");
  for(;;){ alignas(8) char b[4096]; long n=read(in,b,sizeof b); if(n<=0){ sleep(1); continue; } for(char*p=b;p<b+n;){ auto*e=(inotify_event*)p; if(e->len){ char f[340]; snprintf(f,sizeof f,DIR_"/do/%s",e->name); act(e->name); unlink(f); } p+=sizeof *e+e->len; } } }
