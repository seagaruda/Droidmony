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
  const u64 keep=(1ul<<30)|(pac_trap?(1ul<<3):0ul);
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
static void on_ill(int sig,Info*i,Uc*u){
  u32 insn=0xffffffffu;
  if(i->code==2&&u->pc>=4096&&!(u->pc&3)&&kread(u->pc,&insn,4)){
    u64 orig_pc=u->pc; bool hit=true;
    if(insn==0xd50323ffu||insn==0xd50323bfu||insn==0xd50323dfu||insn==0xd503239fu){ u->x[30]=xpac(u->x[30]); u->pc+=4; }
    else if(insn==0xd50321dfu||insn==0xd503219fu){ u->x[17]=xpac(u->x[17]); u->pc+=4; }
    else if(insn==0xd65f0fffu||insn==0xd65f0bffu){ u->x[30]=xpac(u->x[30]); u->pc=u->x[30]; }
    else if((insn&0xfffff000u)==0xdac11000u||(insn&0xfffff3e0u)==0xdac133e0u){ u32 rd=insn&31; if(rd<31)u->x[rd]=xpac(u->x[rd]); u->pc+=4; }
    else hit=false;
    if(hit){ u->pstate&=~(3ul<<10); static u32 nf; if(__atomic_fetch_add(&nf,1,__ATOMIC_RELAXED)<4)say("msh: fpac-fix prog=%s pid=%d pc=%x\n",prog?prog:"?",(u64)sc(N_getpid),orig_pc); return; }
  }
  // another reason than a key: the program's own handler, if it has one (it gets what the kernel gave), otherwise the program ends as it would have
  if(u64 h=own_ill[0];h>1){ if(own_ill[1]&0x80000000u)own_ill[0]=0; ((void(*)(int,Info*,Uc*))h)(sig,i,u); return; }
  Ksa d={0,0,0,0}; sc(N_sigaction,(u64)sig,(u64)&d,0,8);
  u64 m=1ul<<((u32)sig-1); sc(N_sigprocmask,1,(u64)&m,0,8);
  sc(N_tgkill,(u64)sc(N_getpid),(u64)sc(N_gettid),(u64)sig); }
void install_sigill(){ Ksa a={(void*)on_ill,0x4|0x40000000|0x04000000,(void*)rt_sigreturn,0}; sc(N_sigaction,4,(u64)&a,0,8); u64 m=1ul<<3; sc(N_sigprocmask,1,(u64)&m,0,8); }
#ifdef __aarch64__
// Is a key in use here (1: A, 2: B), and is it the one of `was` (4, 8)? Addresses are only signed, never checked, so nothing can trap.
static u64 signs(bool b){ u64 h=0; for(u64 m=1;m<5;m++){ register u64 p asm("x0")=0x10000; register u64 s asm("x1")=m<<4; if(b)asm volatile(".inst 0xdac10420":"+r"(p):"r"(s)); else asm volatile(".inst 0xdac10020":"+r"(p):"r"(s)); h=h*31+(p^0x10000); } return h; }
static u32 keys(u64*was){ u64 a=signs(false),b=signs(true); u32 r=(a?1u:0u)|(b?2u:0u)|(a==was[0]?4u:0u)|(b==was[1]?8u:0u); was[0]=a; was[1]=b; return r; }
static u32 keys_forked(u64*was){ i64 p=sc(220,17); if(!p)sc(N_exit_group,keys(was)); int st=0; if(p<0||sc(260,(u64)p,(u64)&st)!=p)return 0xff; return (u32)st>>8&0xff; }
// The first program tells what this kernel does with the keys: before and after they are switched off, in itself and in a child. fork=f: on and the same; 7: on, but the B key is another; c: still off; 3: on again
void pac_setup(u64 hwcap,u64 hwcap2,bool tell){ u64 was[2]={0,0}; u32 on=0,child=0; if(tell){ on=keys(was)&3; child=keys_forked(was); }
  i64 ctl=sc(N_prctl,60,0xf,0,0); if(ctl<0)ctl=sc(N_prctl,60,2,0,0); pac_trap=true; install_sigill();
  if(tell){ u64 now[2]={0,0}; u32 off=keys(now)&3; say("msh: pac hwcap=%x hwcap2=%x ctl=%d get=%d keys=%x fork=%x, then keys=%x fork=%x\n",hwcap,hwcap2,ctl,sc(N_prctl,61),(u64)on,(u64)child,(u64)off,(u64)keys_forked(now)); } }
#else
void pac_setup(u64,u64,bool){ }
#endif
void install_sigsys(){ Ksa a={(void*)on_sys,0x4|0x40000000|0x08000000|0x04000000|0x10000000,(void*)rt_sigreturn,0}; sc(N_sigaction,31,(u64)&a,0,8); u64 m=(1ul<<30)|(pac_trap?(1ul<<3):0ul); sc(N_sigprocmask,1,(u64)&m,0,8); }
