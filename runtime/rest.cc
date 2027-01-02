// HarmonyOS rests while the phone has stopped the app. HUAWEI's phones stop an app soon after another one is in front, whatever it has asked for, but not the programs it has started: HarmonyOS would run on without its screen, its GPU
// and its buffers, one program after the other would wait for the app, and HarmonyOS' watchdogs would end those, at last the whole system. So all of them are stopped with it (SIGSTOP). The watchdogs know such gaps and begin anew.
// The app writes a byte into the helper's input twice a second (Main.java, heart): 1 if somebody looks at it, 0 if not. If none comes for a while, HarmonyOS rests. It goes on with the first 1, or when the app has run for some
// time without a break: a phone lets a stopped app run for a second now and then, and that is not worth it. An app that is not stopped in the background keeps HarmonyOS going as before.
#include "rt.h"
enum{ QUIET=3000,STEADY=3000,BREAK=1500 }; // ms
struct Ms{ i64 s,ns; }; static i64 ms(){ Ms t; sc(N_clock,1,(u64)&t); return t.s*1000+t.ns/1000000; }
static u32 who[4096]; static int many; // stopped here. What HarmonyOS has stopped itself is left alone
static i64 look(const char*pid,const char*what,char*to,int room){ char b[64]; char*w=b; for(const char*s="/proc/";*s;)*w++=*s++; while(*pid&&w<b+40)*w++=*pid++; while(*what)*w++=*what++; *w=0; i64 f=sc(N_openat,-100,(u64)b,02000000); if(f<0)return 0; i64 n=sc(N_read,f,(u64)to,room-1); sc(N_close,f); if(n<0)n=0; to[n]=0; return n; }
// A program of this HarmonyOS: "msh [T123:][+][!][1]ROOT ...", or the app's own libmsh.so in front of it (main.cc). The helper, which has "-d" there, is none
static bool ours(const char*pid){ char c[700]; const i64 n=look(pid,"/cmdline",c,sizeof c); const u64 k=strlen(c); if((i64)k+1>=n||(!eq(c,"msh")&&(k<10||!eq(c+k-10,"/libmsh.so"))))return false;
  const char*r=c+k+1; if(*r=='T'){ while(*r&&*r!=':')r++; if(*r)r++; } for(const char*s="+!1";*s;s++)if(*r==*s)r++; return eq(r,root); }
static char state(const char*pid){ char c[300]; i64 n=look(pid,"/stat",c,sizeof c); while(n>0&&c[n]!=')')n--; return n>0?c[n+2]:'X'; }
static void stop(){ many=0; for(int turn=0,fresh=1;fresh&&turn<20;turn++){ // one that is not stopped yet may start another: until no new one is there
    fresh=0; i64 d=sc(N_openat,-100,(u64)"/proc",040000|02000000); if(d<0)return; alignas(8) static char b[8192];
    for(i64 n;(n=sc(61,d,(u64)b,sizeof b))>0;)for(i64 at=0;at<n;at+=*(u16*)(b+at+16)){ const char*name=b+at+19; u32 pid=0; const char*c=name; for(;*c>='0'&&*c<='9';c++)pid=pid*10+*c-'0'; if(*c||!pid)continue;
      int i=0; while(i<many&&who[i]!=pid)i++; if(i<many||many==4096||!ours(name))continue; const char s=state(name); if(s=='T'||s=='t'||s=='Z'||s=='X')continue;
      if(!sc(N_kill,pid,19)){ who[many++]=pid; fresh++; } }
    sc(N_close,d); } }
static void go(){ while(many)sc(N_kill,who[--many],18); }
// Runs as a process of its own: the helper may have to wait for a lock of the arena, whose owner rests
void rest_main(){ static const char name[]="msh-rest"; sc(N_prctl,15,(u64)name); i64 last=0,since=0,from=0; bool known=false,rests=false; for(;;){
    struct{ int fd; short want,got; }q={0,1,0}; const i64 a=ms(); i64 room=last+QUIET-a; if(room<0)room=0; Ms t={room/1000,room%1000*1000000}; const bool limit=known&&!rests;
    const i64 k=sc(73,(u64)&q,1,limit?(u64)&t:0,0,8),b=ms(); if(k<0)continue;
    if(k){ u8 z[256]; const i64 n=sc(N_read,0,(u64)z,sizeof z); if(n==-EINTR)continue; if(n<=0)sc(N_exit_group,0); // the app has ended, or it is one that does not tell
      if(b-last>BREAK)since=b; last=b; known=true; if(rests&&(z[n-1]||b-since>=STEADY)){ const int all=many; go(); rests=false; say("msh: HarmonyOS goes on after %d s (%d programs)\n",(u64)((b-from)/1000),(u64)all); } }
    else if(b-a>room+1000)last=b; // this process has been stopped as well, and HarmonyOS with it
    else { stop(); rests=true; from=b; say("msh: the phone has stopped the app, HarmonyOS rests (%d programs)\n",(u64)many); } } }
