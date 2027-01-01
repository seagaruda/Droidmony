// The net under the patched C library: any other place that makes one of our calls is caught by seccomp and answered in a signal handler.
#include "rt.h"
#include "calls.h"
struct Bpf{ u16 code; u8 jt,jf; u32 k; }; struct Prog{ u16 len; Bpf*f; };
static const u16 nrs[]={
#define X(n) n,
CALLS(X)
#undef X
};
enum{ NC=sizeof nrs/2 };
// The number is looked at first: the kernel then remembers for each harmless call that it is always allowed, and does not even run the filter.
int install_filter(){ static Bpf f[600]; int n=0; auto op=[&](u16 c,u32 k,u8 t=0,u8 e=0){ f[n++]={c,t,e,k}; }; op(0x20,0);
  // ranges of allowed / caught numbers, searched by halves
  u32 b[2*NC+2]; int nb=0; for(int i=0;i<NC;i++){ if(!i||nrs[i]!=nrs[i-1]+1){ b[nb++]=nrs[i]; } if(i==NC-1||nrs[i+1]!=nrs[i]+1)b[nb++]=nrs[i]+1; }
  struct R{ static void go(Bpf*f,int&n,u32*b,int lo,int hi){ if(lo==hi){ f[n++]={0x06,0,0,(lo&1)?1u:0x7fff0000u}; return; } int m=(lo+hi)/2; int at=n++; int l0=n; go(f,n,b,lo,m); int len=n-l0; f[at]={0x35,0,0,b[m]}; if(len>255)die("filter too long"); f[at].jt=(u8)len; go(f,n,b,m+1,hi); } };
  R::go(f,n,b,0,nb);  // returns 1 (= a mark) where the call is ours; replaced now by the look at where it came from
  int end=n; for(int i=1;i<end;i++)if(f[i].code==0x06&&f[i].k==1)f[i]={0x05,0,0,(u32)(end-i-1)};
  op(0x20,12); op(0x15,(u32)(RT_BASE>>32),0,2); op(0x20,8); op(0x35,(u32)(RT_END-RT_BASE),0,1); op(0x06,0x00030000); op(0x06,0x7fff0000);
  Prog p={(u16)n,f}; i64 r=sc(N_prctl,38,1,0,0,0); if(r)return r; return sc(N_prctl,22,2,(u64)&p); }
struct Info{ int sig,err,code,pad; u64 addr; int nr; u32 arch; };
struct Uc{ u64 flags,link,ss_sp; int ss_flags,p0; u64 ss_size; u64 mask; u8 p1[120]; u64 p2; u64 fault; u64 x[31]; u64 sp,pc,pstate; };
u64*sig_mask_of_caller; // unused by patched calls
extern "C" void rt_sigreturn();
static u64 nsig;
static void on_sys(int,Info*i,Uc*u){ if(i->code!=1){ return; } if(u->pc-RT_BASE<RT_END-RT_BASE){ static u64 told[8]; u32 n=(u32)u->x[8]; if(n<512&&!(told[n>>6]>>(n&63)&1)){ told[n>>6]|=1ul<<(n&63); say("[refused by Android] call %d\n",(u64)n); } u->x[0]=-ENOSYS; return; }  // Android's own filter for apps
  if(trace&&__atomic_fetch_add(&nsig,1,0)<200)say("[sigsys] call %d from %x\n",(u64)u->x[8],u->pc);
  const u64 keep=keep_sigs();
  if(u->x[8]==135){ u64 o=u->mask,*s=(u64*)u->x[1]; if(s){ u64 m=*s; u->mask=u->x[0]==0?o|m:u->x[0]==1?o&~m:m; u->mask&=~keep; } if(u->x[2])*(u64*)u->x[2]=o; u->x[0]=0; return; }
  u->mask&=~keep; u->x[0]=rt_sys(u->x); }
struct Ksa{ void*h; u64 flags; void*rest; u64 mask; };
static bool kread(u64 ad,void*out,u64 n){ int p[2]={-1,-1}; if(ad<4096||sc(59,(u64)p,02000000))return false; bool ok=sc(N_write,p[1],ad,n)==(i64)n&&sc(N_read,p[0],(u64)out,n)==(i64)n; sc(N_close,p[0]); sc(N_close,p[1]); return ok; }
#ifdef __aarch64__
static inline u64 xpac(u64 p){ register u64 r asm("x30")=p; asm volatile("hint #7":"+r"(r)); return r; }
#else
static inline u64 xpac(u64 p){ return p&0x0000fffffffffffful; }
#endif
u64 own_ill[4];
static bool can_off; static i64 keys_off(){ i64 r=sc(N_prctl,60,0xf,0,0); return r<0?sc(N_prctl,60,2,0,0):r; } // PR_PAC_SET_ENABLED_KEYS: none of them, or else not the B key
// Tells of the 1st, the 10th, the 100th... of these
static void told(const char*what,int sig,u64 pc){ static u64 count[2]; u64 n=__atomic_add_fetch(&count[sig!=4],1,__ATOMIC_RELAXED),p=1; while(p<n)p*=10; if(p==n)say("msh: %s prog=%s pid=%d signal=%d pc=%x n=%d\n",what,prog?prog:"?",(u64)sc(N_getpid),(u64)sig,pc,n); }
// What the instruction at pc checks, by the kind of it: 1 x30, 2 x17, 3 x30 and returns, 32 and more that register. Reading it takes five calls, so what was found is kept
static u32 checks(u64 pc){ static u64 known[256]; u64*k=&known[pc>>2&255],e=__atomic_load_n(k,__ATOMIC_RELAXED); if(e>>8==pc)return (u32)e&255; u32 n=0,r=0;
  if(!kread(pc,&n,4))r=1; // only to be executed, not to be read: it will be the usual one
  else if(n==0xd50323ffu||n==0xd50323bfu||n==0xd50323dfu||n==0xd503239fu)r=1; else if(n==0xd50321dfu||n==0xd503219fu)r=2; else if(n==0xd65f0fffu||n==0xd65f0bffu)r=3;
  else if(((n&0xfffff000u)==0xdac11000u||(n&0xfffff3e0u)==0xdac133e0u)&&(n&31)<31)r=32+(n&31);
  if(r)__atomic_store_n(k,pc<<8|r,__ATOMIC_RELAXED); return r; }
static void on_ill(int sig,Info*i,Uc*u){
  if(i->code==2&&u->pc>=4096&&!(u->pc&3)){ u64 pc=u->pc; u32 r=checks(pc);
    if(r){ u64&x=u->x[r==2?17:r>31?r-32:30]; x=xpac(x); u->pc=r==3?x:pc+4; u->pstate&=~(3ul<<10); if(can_off)keys_off(); // it is on again although it had been switched off: once more, here where it was noticed
      told("fpac-fix",sig,pc); return; } }
  { static u32 said; if(__atomic_fetch_add(&said,1,__ATOMIC_RELAXED)<2){ u32 n=0; kread(u->pc,&n,4); say("msh: sigill prog=%s pid=%d code=%d pc=%x insn=%x lr=%x\n",prog?prog:"?",(u64)sc(N_getpid),(u64)i->code,u->pc,(u64)n,u->x[30]); } }
  // another reason than a key: the program's own handler, if it has one (it gets what the kernel gave), otherwise the program ends as it would have
  if(u64 h=own_ill[0];h>1){ if(own_ill[1]&0x80000000u)own_ill[0]=0; ((void(*)(int,Info*,Uc*))h)(sig,i,u); return; }
  Ksa d={0,0,0,0}; sc(N_sigaction,(u64)sig,(u64)&d,0,8);
  u64 m=1ul<<((u32)sig-1); sc(N_sigprocmask,1,(u64)&m,0,8);
  sc(N_tgkill,(u64)sc(N_getpid),(u64)sc(N_gettid),(u64)sig); }
// The other half of it: the keys were on where a return address was signed and are off where it should be checked (the kernel of the Mate 60 Pro has them on again for a while, it seems after a processor has slept). The check does nothing then, and the
// signature stays in the address' upper bits. Without it, it is the right address. Either the program returns to it as it is (SIGSEGV), or it notices first: most functions of HarmonyOS' keep the address mixed with a secret and compare before they return
// ("autibsp; adrp x9; ldr x9; eor x9,x9,x29; eor x9,x9,x30; subs x15,x15,x9; cbz x15,1f; brk #1; 1: ret", SIGTRAP). x15 is the difference then, and nothing but the signature may make it, or the program ends as it should.
static bool still_signed(int sig,Uc*u){ const u64 lr=u->x[30],to=xpac(lr); if(to==lr||to&3)return false;
  if(sig==11){ if(u->pc!=lr)return false; u->pc=to; }
  else { int r=15; while(r>9&&(!u->x[r]||u->x[r]+u->x[9]!=(u->x[9]^lr^to)))r--; if(r==9)return false; u->x[9]^=lr^to; u->x[r]=0; u->pc+=4; }
  u->x[30]=to; u->pstate&=~(3ul<<10); return true; }
// What the program itself wants done at these two is kept in the kernel, in the place for a restorer, which is not used (without SA_RESTORER the way back is the kernel's own, in the vdso): so it belongs to the process and not to the memory, which a child
// of posix_spawn shares with its parent while it takes all handlers back. In the two lowest bits of a handler: 1: only once (SA_RESETHAND), 2: it has not asked for siginfo
enum : u64 { ONCE=0x80000000ul, RESTORER=0x04000000ul, SIGINFO=4 };
static void on_fault(int sig,Info*i,Uc*u){
  if(i->code>0){ const u64 pc=u->pc; if(still_signed(sig,u)){ told("pac-ret",sig,pc); return; } }
  Ksa k={0,0,0,0}; sc(N_sigaction,(u64)sig,0,(u64)&k,8); const u64 h=(u64)k.rest;
  if(h>=4096){ if(h&1){ k.rest=nullptr; sc(N_sigaction,(u64)sig,(u64)&k,0,8); } ((void(*)(int,Info*,Uc*))(h&~3ul))(sig,i,u); return; }
  if(h==1&&i->code<=0)return; // ignored, and only sent
  Ksa d={0,0,0,0}; sc(N_sigaction,(u64)sig,(u64)&d,0,8); if(i->code<=0)sc(N_tgkill,(u64)sc(N_getpid),(u64)sc(N_gettid),(u64)sig); } // a fault comes again by itself, and ends the program as it would have
i64 fault_action(u64 sig,const u64*act,u64*old,u64 size){ if(size!=8)return -EINVAL; u64 a[4],o[4]={0,0,0,0};
  if(act){ memcpy(a,act,32); const u64 h=a[0],f=a[1]; a[0]=(u64)on_fault; a[1]=(f&~(ONCE|RESTORER))|SIGINFO; a[2]=h<4096?h:h|(f&ONCE?1:0)|(f&SIGINFO?0:2); a[3]&=~keep_sigs(); }
  if(i64 r=sc(N_sigaction,sig,act?(u64)a:0,old?(u64)o:0,8))return r;
  if(old){ const u64 h=o[2]; if(o[0]==(u64)on_fault){ o[0]=h<4096?h:h&~3ul; o[1]=(o[1]&~(u64)SIGINFO)|(h>=4096&&!(h&2)?SIGINFO:0)|(h>=4096&&h&1?ONCE:0); o[2]=0; } memcpy(old,o,32); } return 0; }
static void install_faults(){ const u64 a[4]={0,0,0,0}; fault_action(11,a,nullptr,8); fault_action(5,a,nullptr,8); u64 m=1ul<<10|1ul<<4; sc(N_sigprocmask,1,(u64)&m,0,8); }
void install_sigill(){ Ksa a={(void*)on_ill,0x4|0x40000000|0x04000000,(void*)rt_sigreturn,0}; sc(N_sigaction,4,(u64)&a,0,8); u64 m=1ul<<3; sc(N_sigprocmask,1,(u64)&m,0,8); }
#ifdef __aarch64__
// Is a key in use here (1: A, 2: B), and is it the one of `was` (4, 8)? Addresses are only signed, never checked, so nothing can trap; pacia1716 and pacib1716 do nothing on a processor without keys.
static u64 signs(bool b){ u64 h=0; for(u64 m=1;m<5;m++){ register u64 p asm("x17")=0x10000; register u64 s asm("x16")=m<<4; if(b)asm volatile("hint #10":"+r"(p):"r"(s)); else asm volatile("hint #8":"+r"(p):"r"(s)); h=h*31+(p^0x10000); } return h; }
static u32 keys(u64*was){ u64 a=signs(false),b=signs(true); u32 r=(a?1u:0u)|(b?2u:0u)|(a==was[0]?4u:0u)|(b==was[1]?8u:0u); was[0]=a; was[1]=b; return r; }
static u32 keys_forked(u64*was){ i64 p=sc(220,17); if(!p)sc(N_exit_group,keys(was)); int st=0; if(p<0||sc(260,(u64)p,(u64)&st)!=p)return 0xff; return (u32)st>>8&0xff; }
// The first program tells what this kernel does with the keys, whatever it says of them: before and after they are switched off, in itself and in a child (of a child: 4 and 8 for a key as in the parent; c: off as before; 3: on again)
// A kernel that advertises the keys (PACA) and lets go of them is taken at its word. The Kirin 9000S' advertises none, has them on and lets go of them, but not for good: there the recoveries are needed, too.
void pac_setup(u64 hwcap,u64 hwcap2,bool tell){ u64 was[2]={0,0}; const u32 on=keys(was)&3,child=tell?keys_forked(was):0; const bool said=hwcap&(1ul<<30),hidden=!said&&(on||sc(N_prctl,61,0,0,0,0)>=0); i64 ctl=-EINVAL;
  if(said||hidden){ ctl=keys_off(); can_off=ctl>=0; if(hidden||!can_off){ pac_trap=true; install_sigill(); install_faults(); } }
  if(tell){ u64 now[2]={0,0}; u32 off=keys(now)&3; say("msh: pac hwcap=%x hwcap2=%x ctl=%d get=%d keys=%x fork=%x, then keys=%x fork=%x, recovery %s\n",hwcap,hwcap2,ctl,sc(N_prctl,61,0,0,0,0),(u64)on,(u64)child,(u64)off,(u64)keys_forked(now),pac_trap?"on":"not needed"); } }
#else
void pac_setup(u64,u64,bool){ }
#endif
void install_sigsys(){ Ksa a={(void*)on_sys,0x4|0x40000000|0x08000000|0x04000000|0x10000000,(void*)rt_sigreturn,0}; sc(N_sigaction,31,(u64)&a,0,8); u64 m=keep_sigs(); sc(N_sigprocmask,1,(u64)&m,0,8); }
