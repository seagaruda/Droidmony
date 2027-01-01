// Pointer authentication on Huawei's 5.10 kernels, where a forked child has another B key than its parent: the SIGILL recovery of runtime/filter.cc. On a computer: clang++ with the flags of runtime/build.sh -c runtime/filter.cc -o f.o; aarch64-linux-gnu-g++ -std=c++20 -O1 -static -w -march=armv8.5-a -mbranch-protection=pac-ret+b-key -fno-stack-protector tests/pac.cc f.o -o pac; qemu-aarch64 -cpu max ./pac 0 (child: signal 4), 1 (exit 0), 2 (and other bad instructions, which are the program's own affair), 3 (a return to an address that is still signed, and other SIGSEGVs: all right)
#include "../runtime/rt.h"
#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <unistd.h>
#include <signal.h>
#include <sys/wait.h>
#include <sys/prctl.h>
extern "C" void rt_sigreturn(); asm(".global rt_sigreturn\nrt_sigreturn: mov x8,#139\nsvc #0\n");
bool pac_trap; const char*prog="test"; int trace; char root[256]; int rootlen;
void say(const char*f,...){ va_list a; va_start(a,f); vfprintf(stderr,"%s",a); va_end(a); }
void die(const char*f,...){ abort(); }
extern "C" i64 rt_sys(u64*x){ return -38; }
__attribute__((noinline)) int split(){ volatile char keep[32]; keep[0]=1; int p=(int)sc(220,17); if(!p)sc(167,54,2); /* PR_PAC_RESET_KEYS, the B key */ asm volatile("":::"memory"); return p+keep[0]-1; }
__attribute__((noinline)) int deeper(){ volatile int x=split(); return x; }
static volatile int seen; struct UC{ u64 flags,link,ss_sp; int ss_flags,p0; u64 ss_size; u64 mask; u8 p1[120]; u64 p2; u64 fault; u64 x[31]; u64 sp,pc,pstate; };
static void mine(int s,void*i,void*u){ seen++; ((UC*)u)->pc+=4; }
// As `autibsp; ret` with the key off: back to an address with its signature
extern "C" int still_signed(); asm(".global still_signed\nstill_signed: hint #27\nmov w0,#7\nret\n");
static void fault(){ asm volatile("mov x9,#16\nstr x9,[x9]":::"x9","memory"); } // one instruction that `mine` steps over
static volatile u64 low; static void where(int,void*,void*u){ u64 here; low=(u64)&here; seen++; ((UC*)u)->pc+=4; }
static int bad; static void is(bool ok,const char*w){ if(!ok){ bad++; printf("WRONG: %s\n",w); } }
template<class F> static int ends(F f){ int q=(int)sc(220,17); if(!q){ f(); sc(94,0); } int z; waitpid(q,&z,0); return WIFSIGNALED(z)?WTERMSIG(z):-WEXITSTATUS(z); }
static void set(void*h,u64 flags){ u64 a[4]={(u64)h,flags,0x1234,0}; if(segv_action(a,nullptr,8))abort(); }
static char side[65536]; static int taken(void*){ set(nullptr,0); _exit(0); return 0; } extern "C" int clone(int(*)(void*),void*,int,void*,...);
static int segv(){ set(nullptr,0); is(still_signed()==7,"a signed return"); u64 o[4]; segv_action(nullptr,o,8); is(!o[0],"no handler yet"); is(ends([]{ fault(); })==11,"a fault without a handler ends the program"); is(ends([]{ sc(129,sc(172),11); sc(101,(u64)(const u64[2]){1,0},0); })==11,"SIGSEGV that was sent, without a handler");
  set((void*)1,0); is(!ends([]{ sc(129,sc(172),11); }),"sent, and ignored"); is(ends([]{ fault(); })==11,"a fault cannot be ignored");
  set((void*)mine,4); seen=0; fault(); is(seen==1,"the program's own handler"); is(still_signed()==7&&seen==1,"a signed return is not told to it"); segv_action(nullptr,o,8); is(o[0]==(u64)mine&&o[1]&4&&!(o[1]&0x80000000),"what it has set");
  static int st; int k=clone(taken,side+sizeof side,0x100|0x4000|17,nullptr); waitpid(k,&st,0); seen=0; fault(); is(seen==1,"a child in the same memory has taken only its own handler back"); // CLONE_VM|CLONE_VFORK, as posix_spawn
  is(ends([]{ set((void*)mine,0x80000004); u64 q[4]; segv_action(nullptr,q,8); if(q[0]!=(u64)mine||!(q[1]&0x80000000))_exit(3); still_signed(); fault(); if(seen!=2)_exit(4); fault(); })==11,"once only");
  set((void*)where,0x08000004); u64 ss[3]={(u64)side,0,sizeof side}; sc(132,(u64)ss,0); fault(); is(low>(u64)side&&low<(u64)side+sizeof side,"on a stack of its own"); u64 m=1ul<<10; is(keep_sigs()&m,"never blocked");
  is(!ends([]{ int n=0; for(int i=0;i<20000;i++)n+=still_signed(); if(n!=140000)_exit(5); }),"twenty thousand of them"); puts(bad?"NOT RIGHT":"all right"); return bad; }
int main(int c,char**v){ int mode=atoi(v[1]); if(mode){ pac_trap=true; install_sigill(); } if(mode==3)return segv();
  if(mode==2){ // a real bad instruction goes to the program's own handler; one without a handler still ends it
    own_ill[0]=(u64)mine; own_ill[1]=4; asm volatile("udf #0"); printf("own handler: %d\n",seen);
    int q=(int)sc(220,17); if(!q){ own_ill[0]=0; asm volatile("udf #0"); sc(94,0); } int z; waitpid(q,&z,0); printf("without one: %s %d\n",WIFSIGNALED(z)?"signal":"exit",WIFSIGNALED(z)?WTERMSIG(z):WEXITSTATUS(z));
    q=(int)sc(220,17); if(!q){ own_ill[0]=(u64)mine; own_ill[1]=0x80000004; asm volatile("udf #0"); asm volatile("udf #0"); sc(94,0); } waitpid(q,&z,0); printf("one shot: %s %d\n",WIFSIGNALED(z)?"signal":"exit",WIFSIGNALED(z)?WTERMSIG(z):WEXITSTATUS(z)); }

  int p=deeper(); if(!p){ int s=0; for(int i=0;i<3;i++){ volatile int y=i; s+=y; } sc(94,s==3?0:9); }
  int st; waitpid(p,&st,0); if(WIFSIGNALED(st))printf("child: signal %d\n",WTERMSIG(st)); else printf("child: exit %d\n",WEXITSTATUS(st)); return 0; }
