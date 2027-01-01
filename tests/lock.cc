// The lock of native/ and drivers/ (protocol/lock.h): one at a time, and no wake-up gets lost. The kernel's part is played by a condition here. On the computer: c++ -std=c++20 -pthread -o /tmp/lock tests/lock.cc && /tmp/lock
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <mutex>
#include <thread>
#include <vector>
static std::mutex km; static std::condition_variable kc; static std::atomic<long> slept,woken; static int asleep;
static long kernel(long nr,unsigned*at,int op,unsigned v,void*,void*,int){ if(nr!=98)return -1; std::unique_lock<std::mutex> g(km);
  if(op==128){ if(__atomic_load_n(at,__ATOMIC_SEQ_CST)!=v)return -1; slept++; asleep++; kc.wait(g); asleep--; return 0; } // wakes without a reason are allowed
  if(op==129){ woken++; kc.notify_one(); return asleep?1:0; } return -1; }
#define syscall kernel
#include "../protocol/lock.h"
int main(){ static Lock l; static long n,in; static std::atomic<bool> bad,done; const int T=8,R=200000; std::vector<std::thread> t;
  std::thread guard([]{ for(int i=0;i<600&&!done;i++)std::this_thread::sleep_for(std::chrono::milliseconds(100)); if(!done){ puts("FAILED: everybody sleeps"); _Exit(1); } });
  for(int k=0;k<T;k++)t.emplace_back([k]{ for(int i=0;i<R;i++){ l.lock(); if(in++)bad=true; n++; if(i%64==k)for(volatile int j=0;j<20000;j=j+1); in--; l.unlock(); } });
  for(auto&x:t)x.join(); done=true; guard.join(); if(n!=(long)T*R||l.v||!slept)bad=true; l.lock(); if(l.v!=1)bad=true; const long w=woken; l.unlock(); if(woken!=w)bad=true; // nobody waits: no call
  printf("slept %ld times, woken %ld times\n",slept.load(),woken.load()); puts(bad?"FAILED":"lock: ok"); return bad; }
