// Metadata (colour space, HDR...) travels with the buffer: a table in the pages behind the picture, seen by every process that has the fd.
// NO ATOMIC EXCHANGE IN THERE, and nothing else that reads and writes in one step (swp, ldadd, ldxr; no memset or memcpy either): where Android's allocator gives memory that is not cached (MediaTek), the memory
// cannot do it, and the whole phone goes down with it (SError, kernel panic; seen on a Dimensity 9400+). So there are only plain loads and stores of one word: `turn` is odd while somebody writes, and who reads a
// changed or an odd one reads again. Threads of one process wait for each other at a lock in ordinary memory; between processes a buffer has one owner at a time, which is who writes.
// An entry loses its key first and gets it last, so one whose writer died in the middle is missing, never half there.
#pragma once
#include <fcntl.h>
#include <sched.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>
struct Meta { u32 turn; struct One { u32 key,len; u8 data[504]; } e[15]; }; static const u64 META=8192; static_assert(sizeof(Meta)<=META); static Lock metal;
static void words(volatile void*to,const volatile void*from,size_t n){ auto*d=(volatile u32*)to; auto*s=(const volatile u32*)from; for(size_t i=0;i<n/4;i++)d[i]=s[i]; }
// The tables used last stay mapped, in every process a few. A mapping keeps the whole buffer alive, so it goes when the buffer is given back, or when many others were asked for since.
struct Mapped { volatile Meta*at; u64 dev,ino,off,used; u32 stuck; }; static Mapped kept[16]; static u64 uses; // stuck: the odd turn that a dead writer left
static void unmap(Mapped&k){ if(k.at)munmap((void*)k.at,META); k={}; }
// Which buffer a file is. Before Linux 5.3 all of them share one inode, whose size is 0: then nothing is kept.
static bool same_file(int fd,struct stat&st){ return !fstat(fd,&st)&&st.st_size>0; }
static void meta_forget(int fd){ struct stat st; if(fd<0||!same_file(fd,st))return; metal.lock(); for(auto&k:kept)if(k.at&&k.ino==(u64)st.st_ino&&k.dev==(u64)st.st_dev)unmap(k); metal.unlock(); }
// A buffer without room behind the picture has its table in a file beside it, which nobody can make shorter
enum { SEALED=F_SEAL_SHRINK|F_SEAL_GROW|F_SEAL_SEAL };
static int meta_file(){ const int f=(int)syscall(SYS_memfd_create,"msh-metadata",3u); if(f>=0&&(ftruncate(f,META)||fcntl(f,F_ADD_SEALS,SEALED)<0)){ close(f); return -1; } return f; } // MFD_CLOEXEC|MFD_ALLOW_SEALING
struct Table { Mapped once={}; Mapped*k=nullptr;
  Table(int fd,int size,bool beside=false){ metal.lock(); if(fd<0||size<=0)return; const u64 off=beside?0:((u64)size+4095)&~4095ull; struct stat st; const bool keep=same_file(fd,st)&&(u64)st.st_size>=off+META; uses++;
    if(keep){ Mapped*room=kept; for(auto&x:kept){ if(x.at&&x.ino==(u64)st.st_ino&&x.dev==(u64)st.st_dev&&x.off==off){ x.used=uses; k=&x; } else if(x.at&&uses-x.used>256)unmap(x); if(x.used<room->used)room=&x; } if(k)return; k=room; } else k=&once;
    if(const int s=beside?fcntl(fd,F_GET_SEALS):SEALED;s<0||(s&SEALED)!=SEALED){ k=nullptr; return; }
    void*p=mmap(0,META,PROT_READ|PROT_WRITE,MAP_SHARED,fd,(off_t)off); if(p==MAP_FAILED){ k=nullptr; return; } unmap(*k); *k={(volatile Meta*)p,keep?(u64)st.st_dev:0,keep?(u64)st.st_ino:0,off,uses,0}; }
  ~Table(){ unmap(once); metal.unlock(); }
  Table(const Table&)=delete;
  u32 quiet(){ u32 a=k->at->turn; for(int i=0;(a&1)&&a!=k->stuck&&i<1000;i++){ sched_yield(); const u32 b=k->at->turn; if(b!=a){ a=b; i=0; } } k->stuck=a&1?a:0; __sync_synchronize(); return a; } // waits for who writes, but not for a dead one
  template<class F> bool read(F&&f){ for(int i=0;i<1000;i++){ const u32 a=quiet(); f(*k->at); __sync_synchronize(); if(k->at->turn==a)return true; } return false; }
  template<class F> void write(F&&f){ const u32 t=(k->at->turn|1)+2; k->at->turn=t; __sync_synchronize(); f(*k->at); __sync_synchronize(); k->at->turn=t+1; __sync_synchronize(); }
  int find(u32 key){ for(int i=0;i<15;i++)if(k->at->e[i].key==key+1)return i; return -1; }
  // false: no room
  bool set(u32 key,const void*v,u32 n){ u32 w[126]={}; if(n)memcpy(w,v,n); quiet(); int i=find(key); for(int j=0;i<0&&j<15;j++)if(!k->at->e[j].key)i=j; if(i<0)return false;
    write([&](volatile Meta&m){ auto&e=m.e[i]; e.key=0; __sync_synchronize(); e.len=n; words(e.data,w,(n+3)&~3u); __sync_synchronize(); e.key=key+1; }); return true; }
  // the length, -1: not there, -2: not to be read
  int get(u32 key,u32(&w)[126]){ int n; return read([&](volatile Meta&m){ n=-1; const int i=find(key); if(i<0)return; const u32 l=m.e[i].len; n=l<=sizeof w?(int)l:0; words(w,m.e[i].data,((u32)n+3)&~3u); })?n:-2; }
  int keys(u32(&o)[15]){ int n; return read([&](volatile Meta&m){ n=0; for(auto&e:m.e)if(const u32 x=e.key)o[n++]=x-1; })?n:-2; }
  void erase(u32 key){ quiet(); if(find(key)>=0)write([&](volatile Meta&m){ for(auto&e:m.e)if(e.key==key+1)e.key=0; }); }
};
