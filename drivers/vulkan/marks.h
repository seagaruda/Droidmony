// Handles with a mark: the shaders that read the pixel they draw over (icd.cc). There is no largest number, and what is taken out leaves nothing behind, however many come and go.
#pragma once
#include <stdlib.h>
template<class H,class LockT> struct Marks {
  struct One { H h; One*next; }; One*all[1024]={}; int n=0; LockT l;
  static unsigned slot(H h){ auto v=(unsigned long long)h; return (unsigned)(v>>4^v>>14)&1023; }
  One**at(H h){ One**p=&all[slot(h)]; while(*p&&(*p)->h!=h)p=&(*p)->next; return p; }
  bool any()const{ return __atomic_load_n(&n,__ATOMIC_ACQUIRE)!=0; }
  bool add(H h){ auto*q=(One*)malloc(sizeof(One)); l.lock(); One**p=at(h); const bool had=*p; if(!had&&q){ *q={h,nullptr}; *p=q; __atomic_add_fetch(&n,1,__ATOMIC_RELEASE); } l.unlock(); if(had)free(q); return had||q; } // false: no memory
  void drop(H h){ if(!any())return; l.lock(); One**p=at(h),*q=*p; if(q){ *p=q->next; __atomic_sub_fetch(&n,1,__ATOMIC_RELEASE); } l.unlock(); free(q); }
  bool has(H h){ if(!any())return false; l.lock(); const bool r=*at(h); l.unlock(); return r; }
};
