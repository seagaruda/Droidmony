// msh_clip: text that is copied in HarmonyOS can be pasted in Android and the other way round (app: Clip.kt). A service of init.msh.cfg, because only those have the permission to read the clipboard; it starts when the system is up, as news of the clipboard goes only to who asked for it while a user was there.
// In /dev/msh/clip: "harmony", what was copied in HarmonyOS, written here; "android", what was copied in Android, written by the app. Both are plain text and come under their names only when they are whole.
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/inotify.h>
#include <sys/stat.h>
#include <unistd.h>
#define DIR_ "/dev/msh/clip"
enum { MOST=400000, LOCAL=1 }; // MOST: Android refuses what is much larger

// HarmonyOS' public functions for its clipboard and for what lies in it
static void*board,*watcher; static int wake[2]; static char*last; // last: what both sides have, so that nothing goes round in circles
static void*(*make)(),*(*observer)(),*(*get)(void*,int*),*(*data)(),*(*record)(),*(*plain)(); static int(*observe)(void*,void*,void(*)(void*,int),void(*)(void*)),(*subscribe)(void*,int,const void*),(*set)(void*,void*),(*add)(void*,void*),(*put)(void*,void*),(*fill)(void*,const char*),(*primary)(void*,void*); static void(*dataEnd)(void*),(*recordEnd)(void*),(*plainEnd)(void*); static const char*(*content)(void*);
static bool ready(){ bool ok=true; auto lib=[&](const char*n){ char p[80]; snprintf(p,sizeof p,"/system/lib64/ndk/%s",n); void*l=dlopen(p,RTLD_NOW); if(!l){ printf("msh_clip: %s\n",dlerror()); ok=false; } return l; };
  void*p=lib("libpasteboard.so"),*u=lib("libudmf.so"); if(!ok)return false; auto f=[&](auto&to,void*l,const char*n){ *(void**)&to=dlsym(l,n); if(!to){ printf("msh_clip: no %s\n",n); ok=false; } };
  f(make,p,"OH_Pasteboard_Create"); f(observer,p,"OH_PasteboardObserver_Create"); f(observe,p,"OH_PasteboardObserver_SetData"); f(subscribe,p,"OH_Pasteboard_Subscribe"); f(get,p,"OH_Pasteboard_GetData"); f(set,p,"OH_Pasteboard_SetData");
  f(data,u,"OH_UdmfData_Create"); f(dataEnd,u,"OH_UdmfData_Destroy"); f(add,u,"OH_UdmfData_AddRecord"); f(primary,u,"OH_UdmfData_GetPrimaryPlainText"); f(record,u,"OH_UdmfRecord_Create"); f(recordEnd,u,"OH_UdmfRecord_Destroy"); f(put,u,"OH_UdmfRecord_AddPlainText");
  f(plain,u,"OH_UdsPlainText_Create"); f(plainEnd,u,"OH_UdsPlainText_Destroy"); f(fill,u,"OH_UdsPlainText_SetContent"); f(content,u,"OH_UdsPlainText_GetContent"); return ok; }

static void changed(void*,int){ char c=1; (void)!write(wake[1],&c,1); }
static void nothing(void*){}
static void keep(const char*t){ char*n=strdup(t); if(n){ free(last); last=n; } }

static void fromHarmony(){ int e=0; void*d=get(board,&e); if(!d){ if(e)printf("msh_clip: cannot read: %d\n",e); return; } void*t=plain(); const char*c=t&&!primary(d,t)?content(t):nullptr;
  if(c&&*c&&strlen(c)<=MOST&&(!last||strcmp(c,last))){ FILE*f=fopen(DIR_"/harmony.new","w"); if(f){ bool ok=fputs(c,f)>=0; if(fclose(f))ok=false; if(ok&&!rename(DIR_"/harmony.new",DIR_"/harmony"))keep(c); else unlink(DIR_"/harmony.new"); } }
  if(t)plainEnd(t); dataEnd(d); }
static void fromAndroid(){ int f=open(DIR_"/android",O_RDONLY|O_CLOEXEC); if(f<0)return; unlink(DIR_"/android"); char*b=(char*)malloc(MOST+1); long n=0,k; while(b&&n<MOST&&(k=read(f,b+n,(size_t)(MOST-n)))>0)n+=k; close(f); if(!b)return; b[n]=0;
  if(n&&(!last||strcmp(b,last))){ void*d=data(),*r=record(),*t=plain(); if(d&&r&&t&&!fill(t,b)&&!put(r,t)&&!add(d,r)){ char*before=last; last=strdup(b); /* before it is set: the news of it comes back at once */ int e=set(board,d); if(e){ printf("msh_clip: cannot write: %d\n",e); free(last); last=before; } else free(before); } if(t)plainEnd(t); if(r)recordEnd(r); if(d)dataEnd(d); }
  free(b); }

int main(){ freopen("/dev/kmsg","w",stdout); setvbuf(stdout,nullptr,_IOLBF,0); umask(077); mkdir(DIR_,0700); unlink(DIR_"/harmony"); if(pipe2(wake,O_CLOEXEC|O_NONBLOCK)||!ready()||!(board=make())||!(watcher=observer())||observe(watcher,nullptr,changed,nothing))for(;;)pause();
  for(int had=0;;sleep(1)){ int e=subscribe(board,LOCAL,watcher); if(!e)break; if(e!=had)printf("msh_clip: not yet: %d\n",had=e); } printf("msh_clip: at work\n");
  int in=inotify_init1(IN_CLOEXEC|IN_NONBLOCK); inotify_add_watch(in,DIR_,IN_MOVED_TO); fromAndroid(); pollfd p[2]={{wake[0],POLLIN,0},{in,POLLIN,0}};
  for(;;){ if(poll(p,2,-1)<0){ sleep(1); continue; } alignas(8) char b[4096]; if(p[0].revents){ while(read(wake[0],b,sizeof b)>0){} fromHarmony(); }
    if(p[1].revents){ bool ours=false; long n; while((n=read(in,b,sizeof b))>0)for(char*q=b;q<b+n;){ auto*e=(inotify_event*)q; ours|=e->len&&!strcmp(e->name,"android"); q+=sizeof *e+e->len; } if(ours)fromAndroid(); } } }
