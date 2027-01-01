// Buffers come from the Android app (those that can be shown) or from the kernel's dma-buf heap;
// fences are from a KGSL timeline or sync source (Adreno) or from a clock of our own (Mali, kbase.h), real sync files that the GPU and Android understand.
#pragma once
#include "disp.h"
#include "kbase.h"
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sched.h>
#include <time.h>
#include <unistd.h>
#include <dlfcn.h>
#include "lock.h"
#ifdef SYSTEM_NEW
void*operator new(size_t n); void operator delete(void*p)noexcept;
#else
void*operator new(size_t n){ return calloc(1,n); } void operator delete(void*p)noexcept{ free(p); } void operator delete(void*p,size_t)noexcept{ free(p); }
#endif
#define EXPORT extern "C" __attribute__((visibility("default")))
struct NB { u32 id; u64 off,size; u32 w,h,stride,fmt; u64 usage; }; // off: the inode, which names a dma-buf in every process
struct PL { NB nb; int dst[4],crop[4]; u32 alpha,blend,flags,color; };
struct BufferHandle { int fd,width,stride,height,size,format; u64 usage; void*virAddr; u64 phyAddr; u32 reserveFds,reserveInts; int reserve[]; };
// What goes along with a buffer behind the bridge (gralloc.cc): [0] the file with its metadata, [1] this number, [2] where the colours of a video picture begin if that is not right behind an even number of rows
enum { BESIDE=0x4d534831 }; static inline bool beside(const BufferHandle&h){ return h.reserveFds==1&&h.reserveInts==2&&h.reserve[1]==BESIDE; }
static inline u64 uv_at(const BufferHandle&h){ return beside(h)&&h.reserve[2]?(u64)h.reserve[2]:(u64)h.stride*(u32)((h.height+1)&~1); }
// KGSL SYNCSOURCE_CREATE, CREATE_FENCE and SIGNAL_FENCE use these layouts.
struct SyncSource { u32 id,pad[3]; };
struct SourceFence { u32 id; int fd; u32 pad[4]; };
struct PendingFence { u64 seq; int fd; PendingFence*next; };
struct Ctx { int s=-1,kgsl=-1; Kbase mali; u32 tl=0; bool use_source=false; u32 source_id=0; PendingFence*pending=nullptr; u64 submits=0,done=0; }; static Ctx X; static Lock Xl;
static u64 now(){ timespec t; clock_gettime(CLOCK_MONOTONIC,&t); return t.tv_sec*1000000000ull+t.tv_nsec; }
static bool d_send(int s,const DMsg&m,size_t n,const int*fds,int nf){ iovec v={(void*)&m,n}; alignas(8) char c[CMSG_SPACE(4*(D_MAXL+1))]; msghdr h; memset(&h,0,sizeof h); h.msg_iov=&v; h.msg_iovlen=1; if(nf){ memset(c,0,sizeof c); h.msg_control=c; h.msg_controllen=CMSG_SPACE(4*nf); cmsghdr*q=CMSG_FIRSTHDR(&h); q->cmsg_level=SOL_SOCKET; q->cmsg_type=SCM_RIGHTS; q->cmsg_len=CMSG_LEN(4*nf); memcpy(CMSG_DATA(q),fds,4*nf); } ssize_t r; do r=sendmsg(s,&h,MSG_NOSIGNAL); while(r<0&&errno==EINTR); return r==(ssize_t)n; }
static bool d_recv(int s,DMsg&m,int*fd){ iovec v={&m,sizeof m}; alignas(8) char c[CMSG_SPACE(16)]; msghdr h; memset(&h,0,sizeof h); h.msg_iov=&v; h.msg_iovlen=1; h.msg_control=c; h.msg_controllen=sizeof c; ssize_t r; do r=recvmsg(s,&h,MSG_CMSG_CLOEXEC); while(r<0&&errno==EINTR); if(fd)*fd=-1; if(r<(ssize_t)D_HEAD)return false; for(cmsghdr*q=CMSG_FIRSTHDR(&h);q;q=CMSG_NXTHDR(&h,q))if(q->cmsg_type==SCM_RIGHTS){ int f; memcpy(&f,CMSG_DATA(q),4); if(fd)*fd=f; else close(f); } return true; }
static int d_connect(){ int s=socket(AF_UNIX,SOCK_SEQPACKET|SOCK_CLOEXEC,0); if(s<0)return -1; sockaddr_un a; memset(&a,0,sizeof a); a.sun_family=AF_UNIX; strcpy(a.sun_path,MSHDISP); if(connect(s,(sockaddr*)&a,offsetof(sockaddr_un,sun_path)+strlen(MSHDISP)+1)){ close(s); return -1; } return s; }
static bool up(){ if(X.s>=0)return true; Xl.lock(); if(X.s<0)X.s=d_connect(); Xl.unlock(); return X.s>=0; }
static bool nb_from(const BufferHandle*h,NB*n){ struct stat st; if(!h||h->fd<0||fstat(h->fd,&st))return false; *n=NB{1,(u64)st.st_ino,(u64)h->size,(u32)h->width,(u32)h->height,(u32)h->stride,(u32)h->format,h->usage}; return true; }
// ---- fences ----
struct KtCreate { u64 seqno; u32 id,pad; }; struct KtVal { u64 seqno; u32 tl,pad; }; struct KtSignal { u64 p; u32 count,size; }; struct KtGet { u64 seqno; u32 tl; int fd; };
// One timeline for each screen: a number that is done means that all before it are, which holds for the pictures of one screen only.
// Older KGSL kernels have independent sync files instead of timelines.
// The display handshake runs under the composer's lock before any frames.
static bool fences(Ctx&c=X){
  if(c.tl||c.use_source||c.mali.fd>=0)return true;
  if(c.kgsl<0)c.kgsl=open("/dev/kgsl-3d0",O_RDWR|O_CLOEXEC);
  if(c.kgsl<0)return kb_start(c.mali);
  KtCreate timeline={};
  if(!ioctl(c.kgsl,_IOWR(9,0x58,KtCreate),&timeline)){
    c.tl=timeline.id;
    return c.tl!=0;
  }
  if(errno!=ENOTTY&&errno!=EINVAL&&errno!=EOPNOTSUPP&&errno!=ENOSYS)return false;
  SyncSource source={};
  if(ioctl(c.kgsl,_IOWR(9,0x40,SyncSource),&source))return false;
  c.source_id=source.id; c.use_source=true;
  return true;
}
// One private fd per frame, a duplicate for each layer.
// Xl is held from the done check until the fence is queued. Otherwise a
// completion arriving during creation could leave a fence waiting forever.
static int source_fd(Ctx&c,u64 seq){
  for(auto*p=c.pending;p;p=p->next)if(p->seq==seq)return fcntl(p->fd,F_DUPFD_CLOEXEC,0);
  auto*p=(PendingFence*)malloc(sizeof(PendingFence));
  if(!p)return -1;
  SourceFence f={c.source_id,-1,{}};
  if(ioctl(c.kgsl,_IOWR(9,0x42,SourceFence),&f)||f.fd<0){ free(p); return -1; }
  fcntl(f.fd,F_SETFD,FD_CLOEXEC);
  *p={seq,f.fd,c.pending}; c.pending=p;
  return fcntl(f.fd,F_DUPFD_CLOEXEC,0);
}
// D_DONE can skip frames. Retry transient failures on the next acknowledgement.
static void source_done(Ctx&c){
  for(auto**at=&c.pending;*at;){
    auto*p=*at;
    if(p->seq>c.done){ at=&p->next; continue; }
    SourceFence f={c.source_id,p->fd,{}};
    int r;
    do r=ioctl(c.kgsl,_IOWR(9,0x43,SourceFence),&f); while(r<0&&errno==EINTR);
    if(r<0&&errno!=EBADF&&errno!=EINVAL){ at=&p->next; continue; }
    *at=p->next; close(p->fd); free(p);
  }
}
// -1: the picture is on the screen already; NO_FENCE: it is not, and no fence could be made for it.
enum { NO_FENCE=-2 };
static int seq_fd(Ctx&c,u64 seq){
  if(__atomic_load_n(&c.done,__ATOMIC_ACQUIRE)>=seq)return -1;
  if(c.mali.fd>=0||c.use_source){
    Xl.lock();
    int fd=-1;
    if(seq>c.done&&(fd=c.mali.fd>=0?kb_fence(c.mali,seq):source_fd(c,seq))<0)fd=NO_FENCE;
    Xl.unlock();
    return fd;
  }
  KtGet g={seq,c.tl,-1}; if(!ioctl(c.kgsl,_IOWR(9,0x5C,KtGet),&g)&&g.fd>=0)return g.fd;
  return __atomic_load_n(&c.done,__ATOMIC_ACQUIRE)>=seq?-1:NO_FENCE;
}
static void seq_done(Ctx&c,u64 seq){
  Xl.lock();
  bool on=seq>c.done;
  if(on)__atomic_store_n(&c.done,seq,__ATOMIC_RELEASE);
  if(on&&c.mali.fd>=0)kb_done(c.mali,seq);
  if(c.use_source)source_done(c);
  Xl.unlock();
  if(on&&c.kgsl>=0&&c.tl){ KtVal v={seq,c.tl,0}; KtSignal s={(u64)&v,1,sizeof v}; ioctl(c.kgsl,_IOW(9,0x5B,KtSignal),&s); }
}
// ---- buffers ----
struct HeapAlloc { u64 len; u32 fd,fd_flags; u64 heap_flags; };
// Older Android kernels expose the system heap through ION. Heap IDs vary by device.
struct IonHeap { char name[32]; u32 type,id,reserved[3]; };
struct IonQuery { u32 count,pad; u64 heaps; u32 reserved[2]; };
struct IonAlloc { u64 len; u32 mask,flags,fd,pad; };
static int open_heap(u32&mask){
  int h=open("/dev/dma_heap/system",O_RDONLY|O_CLOEXEC);
  if(h>=0||errno!=ENOENT)return h;
  h=open("/dev/ion",O_RDONLY|O_CLOEXEC);
  if(h<0)return -1;
  IonHeap heaps[32]={}; IonQuery q={32,0,(u64)heaps,{}};
  if(!ioctl(h,_IOWR('I',8,IonQuery),&q)){
    for(u32 i=0;i<q.count&&i<32;i++){
      if(heaps[i].id<32&&!strncmp(heaps[i].name,"system",32)){
        mask=1u<<heaps[i].id; return h;
      }
    }
    errno=ENODEV;
  }
  int e=errno; close(h); errno=e; return -1;
}
static int heap_alloc(u64 n){
  static int h=-1; static u32 mask=0; static Lock lock;
  lock.lock(); if(h<0)h=open_heap(mask); int fd=h; lock.unlock();
  if(fd<0)return -1;
  n=(n+4095)&~4095ull;
  if(mask){
    IonAlloc a={n,mask,1,0,0}; // ION_FLAG_CACHED, paired with cpu_sync
    return ioctl(fd,_IOWR('I',0,IonAlloc),&a)?-1:(int)a.fd;
  }
  HeapAlloc a={n,0,O_RDWR|O_CLOEXEC,0};
  return ioctl(fd,_IOWR('H',0,HeapAlloc),&a)?-1:(int)a.fd;
}
static bool ask(DMsg&m,int*fd){ if(!up())return false; static Lock l; l.lock(); bool ok=d_send(X.s,m,D_HEAD,nullptr,0)&&d_recv(X.s,m,fd); l.unlock(); return ok; }
static int ask_alloc(DMsg&m){ int fd=-1; return ask(m,&fd)?fd:-1; }
static int app_plain(u64 n,bool lent){ DMsg m; memset(&m,0,D_HEAD); m.type=D_PLAIN; m.n=lent; m.size=(n+4095)&~4095ull; return ask_alloc(m); }
static int plain_alloc(u64 n){ int fd=heap_alloc(n); return fd>=0?fd:app_plain(n,false); }
static int screen_alloc(u32 w,u32 h,u32 fmt,u64 usage,u32 stride,u64 size){ if(!d_screen(fmt,usage))return -1; DMsg m; memset(&m,0,D_HEAD); m.type=D_ALLOC; m.w=(int)w; m.h=(int)h; m.fmt=fmt; m.usage=usage; m.stride=stride; m.size=size; return ask_alloc(m); }
// The same as Android's allocator likes it, which the answer tells (behind the bridge, vkbridge/)
static int app_alloc(u32 w,u32 h,u32 fmt,u64 usage,u32&stride,u64&size){ DMsg m; memset(&m,0,D_HEAD); m.type=D_ALLOC; m.n=1; m.w=(int)w; m.h=(int)h; m.fmt=fmt; m.usage=usage; int fd=ask_alloc(m); if(fd>=0){ stride=m.stride; size=m.size; } return fd; }
static void app_told(u32 type,int fd){ struct stat st; if(X.s<0||fstat(fd,&st))return; DMsg m; memset(&m,0,D_HEAD); m.type=type; m.seq=(u64)st.st_ino; d_send(X.s,m,D_HEAD,nullptr,0); } // D_FREE, D_HOLD
static void screen_free(int fd,u32 fmt,u64 usage){ if(d_screen(fmt,usage))app_told(D_FREE,fd); }
struct BufSync { u64 flags; }; static void cpu_sync(int fd,bool end){ BufSync s={3ull|(end?4:0)}; ioctl(fd,_IOW('b',0,BufSync),&s); }
