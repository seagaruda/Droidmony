// Pointer authentication on Huawei's 5.10 kernels, where a forked child has another B key than its parent: the SIGILL recovery of runtime/filter.cc. On a computer: clang++ with the flags of runtime/build.sh -c runtime/filter.cc -o f.o; aarch64-linux-gnu-g++ -std=c++20 -O1 -static -w -march=armv8.5-a -mbranch-protection=pac-ret+b-key -fno-stack-protector tests/pac.cc f.o -o pac; qemu-aarch64 -cpu max ./pac 0 (child: signal 4), 1 (exit 0), 2 (and other bad instructions, which are the program's own affair)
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
static int seen; struct UC{ u64 flags,link,ss_sp; int ss_flags,p0; u64 ss_size; u64 mask; u8 p1[120]; u64 p2; u64 fault; u64 x[31]; u64 sp,pc,pstate; };
static void mine(int s,void*i,void*u){ seen++; ((UC*)u)->pc+=4; }
int main(int c,char**v){ int mode=atoi(v[1]); if(mode){ pac_trap=true; install_sigill(); }
  if(mode==2){ // a real bad instruction goes to the program's own handler; one without a handler still ends it
    own_ill[0]=(u64)mine; own_ill[1]=4; asm volatile("udf #0"); printf("own handler: %d\n",seen);
    int q=(int)sc(220,17); if(!q){ own_ill[0]=0; asm volatile("udf #0"); sc(94,0); } int z; waitpid(q,&z,0); printf("without one: %s %d\n",WIFSIGNALED(z)?"signal":"exit",WIFSIGNALED(z)?WTERMSIG(z):WEXITSTATUS(z));
    q=(int)sc(220,17); if(!q){ own_ill[0]=(u64)mine; own_ill[1]=0x80000004; asm volatile("udf #0"); asm volatile("udf #0"); sc(94,0); } waitpid(q,&z,0); printf("one shot: %s %d\n",WIFSIGNALED(z)?"signal":"exit",WIFSIGNALED(z)?WTERMSIG(z):WEXITSTATUS(z)); }

  int p=deeper(); if(!p){ int s=0; for(int i=0;i<3;i++){ volatile int y=i; s+=y; } sc(94,s==3?0:9); }
  int st; waitpid(p,&st,0); if(WIFSIGNALED(st))printf("child: signal %d\n",WTERMSIG(st)); else printf("child: exit %d\n",WEXITSTATUS(st)); return 0; }
