// What travels with a buffer (drivers/display/meta.h), with files in the place of buffers. On the computer: c++ -std=c++20 -pthread -o /tmp/meta tests/meta.cc && /tmp/meta
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <signal.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <vector>
#include "../protocol/disp.h"
struct Lock { std::atomic_flag f=ATOMIC_FLAG_INIT; void lock(){ while(f.test_and_set())std::this_thread::yield(); } void unlock(){ f.clear(); } };
static bool old_kernel; static int look(int fd,struct stat*st){ int r=fstat(fd,st); if(old_kernel){ st->st_size=0; st->st_ino=7; } return r; }
#define fstat(fd,st) look(fd,st)
#include "../drivers/display/meta.h"
static int bad; static void is(bool ok,const char*what){ if(!ok){ printf("wrong: %s\n",what); bad++; } }
enum { SIZE=10000, OFF=12288 };
static bool beside; // the table in a file of its own, as behind the bridge
static int file(){ if(beside)return meta_file(); char n[]="/tmp/metaXXXXXX"; int fd=mkstemp(n); unlink(n); if(ftruncate(fd,OFF+META))abort(); return fd; }
static bool set(int fd,u32 key,const void*v,u32 n){ Table t(fd,SIZE,beside); return t.k&&t.set(key,v,n); }
static int get(int fd,u32 key,u32(&w)[126]){ Table t(fd,SIZE,beside); return t.k?t.get(key,w):-3; }
static int mapped(){ int n=0; for(auto&k:kept)n+=k.at!=nullptr; return n; }
static void all(){ u32 w[126],o[15]; int a=file(),b=file(); u8 v[504]; for(int i=0;i<504;i++)v[i]=(u8)(i*7+1);
  is(get(a,1,w)==-1,"found in an empty table"); is(set(a,1,v,5)&&get(a,1,w)==5&&!memcmp(w,v,5),"five bytes"); is(get(b,1,w)==-1,"from another buffer"); is(set(a,1,v,504)&&get(a,1,w)==504&&!memcmp(w,v,504),"a full entry"); is(set(a,0,v,0)&&get(a,0,w)==0,"an empty value");
  for(u32 i=2;i<15;i++)is(set(a,i,v+i,3),"room"); is(!set(a,99,v,1),"a sixteenth entry"); { Table t(a,SIZE,beside); is(t.keys(o)==15,"all keys"); t.erase(1); is(t.keys(o)==14,"one less"); } is(get(a,1,w)==-1,"still there"); is(set(a,99,v,1)&&get(a,99,w)==1,"room again");
  int c=dup(a); is(get(c,14,w)==3&&!memcmp(w,v+14,3),"the same buffer by another number");
  { Table t(a,SIZE,beside); auto&m=*t.k->at; m.turn=m.turn|1; m.e[3].key=0; } // somebody died while writing
  is(get(a,0,w)==0&&get(a,99,w)==1,"a dead writer blocks the readers"); is(set(a,2,v,9)&&get(a,2,w)==9&&!memcmp(w,v,9),"a dead writer blocks the next one"); { Table t(a,SIZE,beside); is(!(t.k->at->turn&1)&&!t.k->stuck,"still marked"); }
  close(c); meta_forget(a); close(a); meta_forget(b); close(b); is(!mapped(),"a buffer is kept although it was given back"); }
int main(){ beside=true; all(); { int a=file(); u32 w[126]; is(ftruncate(a,0)!=0,"a table that can be cut off"); int p[2]; if(pipe(p))abort(); is(get(p[0],1,w)==-3,"a file of another kind"); beside=false; int b=file(); beside=true; is(get(b,1,w)==-3,"a file that is not sealed"); meta_forget(a); close(a); close(b); close(p[0]); close(p[1]); } beside=false;
  all(); old_kernel=true; all(); { int a=file(); u32 w[126]; get(a,1,w); is(!mapped(),"kept without knowing which buffer it is"); close(a); } old_kernel=false;
  int f[40]; u32 w[126]; for(int i=0;i<40;i++){ f[i]=file(); is(set(f[i],5,&i,4),"set"); } is(mapped()==16,"more than a few are kept"); for(int i=0;i<40;i++)is(get(f[i],5,w)==4&&(int)w[0]==i,"mixed up"); for(int i=0;i<300;i++)get(f[3],5,w); is(mapped()==1,"kept for too long");
  { u8 v[4]={1,2,3,4}; const int n=dup(f[3]); meta_forget(f[3]); dup2(f[4],f[3]); is(get(f[3],5,w)==4&&w[0]==4,"a number used again"); close(n); (void)v; }
  // another process writes, this one reads in several threads: always whole
  int a=f[9]; pid_t p=fork(); if(!p)for(u32 x=0;;x++){ u8 v[504]; memset(v,(int)(x&255),504); set(a,7,v,1+x%504); }
  std::atomic<long> seen{0}; std::vector<std::thread> t; for(int k=0;k<4;k++)t.emplace_back([&]{ u32 w[126]; for(int i=0;i<100000;i++){ int n=get(a,7,w); if(n<=0){ if(i>1000&&n!=-1)is(false,"not to be read"); continue; } seen++; for(int j=1;j<n;j++)if(((u8*)w)[j]!=((u8*)w)[0]){ is(false,"half written"); return; } } });
  for(auto&x:t)x.join(); kill(p,SIGKILL); waitpid(p,nullptr,0); is(seen>0,"never read"); u8 v[504]={}; is(set(a,7,v,504)&&get(a,7,w)==504,"after the other process was killed");
  puts(bad?"FAILED":"meta: ok"); return bad!=0; }
