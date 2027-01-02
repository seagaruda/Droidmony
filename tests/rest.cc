// HarmonyOS' programs rest while the phone has stopped the app (runtime/rest.cc). Shell scripts that are called as the programs are play their part: each writes the time into a file, over and over.
// On a computer: clang++ with the flags of runtime/build.sh -c runtime/rest.cc -o r.o; aarch64-linux-gnu-g++ -std=c++20 -static tests/rest.cc r.o -o rest; qemu-aarch64 rest (Linux, half a minute)
#include "../runtime/rt.h"
#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <string>
#include <unistd.h>
#include <signal.h>
#include <time.h>
#include <sys/stat.h>
#include <sys/wait.h>
char root[256]; int rootlen; const char*prog="test"; int trace; bool pac_trap; void rest_main();
void say(const char*f,...){ char b[300]; int n=0; va_list a; va_start(a,f); for(;*f;f++){ if(*f=='%'&&*++f=='d')n+=sprintf(b+n,"%lu",va_arg(a,u64)); else b[n++]=*f; } va_end(a); fwrite(b,1,n,stderr); }
void die(const char*,...){ abort(); }
static long ms(){ timespec t; clock_gettime(CLOCK_MONOTONIC,&t); return t.tv_sec*1000+t.tv_nsec/1000000; }
static int bad; static void is(bool ok,const char*what){ printf("  %-78s %s\n",what,ok?"ok":"WRONG"); bad+=!ok; fflush(stdout); }
static std::string dir; static pid_t start(const char*before,const char*name,const char*word0="msh"){ // BEFORE/tmp/.../root as a path of its own, so that the shell finds a script there
  std::string r=dir+name+"/root",said=*before?std::string(before)+r:r,at=*before?dir+"cwd/"+said:r; (void)!system(("mkdir -p '"+at.substr(0,at.rfind('/'))+"' "+dir+"cwd").c_str());
  FILE*f=fopen(at.c_str(),"w"); fprintf(f,"while :; do echo x >> %s$$; sleep 0.05; done\n",dir.c_str()); fclose(f); pid_t p=fork(); if(!p){ if(chdir((dir+"cwd").c_str()))_exit(1); execl("/bin/sh",word0,said.c_str(),"/system/bin/something","something",(char*)0); _exit(1); } return p; }
static long size(pid_t p){ struct stat s; return stat((dir+std::to_string(p)).c_str(),&s)?-1:s.st_size; }
static bool runs(pid_t p){ const long a=size(p); usleep(400000); return size(p)>a; }
int main(){ char t[]="/tmp/rest.XXXXXX"; dir=std::string(mkdtemp(t))+"/"; rootlen=snprintf(root,256,"%shere/root",dir.c_str());
  pid_t a=start("","here"),b=start("T123:","here"),c=start("1","here","/data/app/x/lib/arm64/libmsh.so"),other=start("","there"),held=start("","here"); sleep(1); kill(held,SIGSTOP);
  int q[2]; (void)!pipe(q); pid_t r=fork(); if(!r){ dup2(q[0],0); close(q[0]); close(q[1]); rest_main(); } close(q[0]); auto beat=[&](char v){ (void)!write(q[1],&v,1); }; auto for_=[&](int n,char v){ while(n--){ beat(v); usleep(500000); } };
  sleep(4); is(runs(a)&&runs(b)&&runs(c),"an app that does not tell: nothing happens");
  for_(8,1); is(runs(a)&&runs(b)&&runs(c),"the app tells: they run");
  for_(1,0); usleep(1500000); is(runs(a),"a pause of two seconds"); beat(0);
  sleep(4); is(!runs(a)&&!runs(b)&&!runs(c),"the app is stopped: so are they"); is(runs(other),"another HarmonyOS is not");
  for_(2,0); is(!runs(a),"the app runs for a second, nobody looks: they rest on"); sleep(2);
  for_(7,0); usleep(100000); is(runs(a)&&runs(b)&&runs(c),"it goes on running: so do they"); is(!runs(held),"what was stopped before stays so");
  sleep(4); is(!runs(a),"stopped again"); const long was=size(a); beat(1); usleep(150000); is(size(a)>was,"somebody looks: at once");
  for_(4,1); close(q[1]); int z=0; usleep(200000); is(waitpid(r,&z,WNOHANG)==r&&!z,"the app has ended: nobody waits for it"); sleep(4); is(runs(a),"and they run");
  for(pid_t p:{a,b,c,other,held}){ kill(p,SIGKILL); waitpid(p,&z,0); } (void)!system(("rm -rf "+dir).c_str()); puts(bad?"NOT RIGHT":"all right"); return bad!=0; }
