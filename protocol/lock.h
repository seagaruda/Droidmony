// The lock of native/ and drivers/: who finds it taken looks a little longer, then sleeps in the kernel until it is free. For the threads of one process only, never in shared memory (the futex is a private one).
// 0: free, 1: taken, 2: taken and somebody may sleep. Needs syscall() from whoever includes this.
#pragma once
struct Lock { unsigned v=0;
  bool take(){ unsigned z=0; return __atomic_compare_exchange_n(&v,&z,1,false,__ATOMIC_ACQUIRE,__ATOMIC_RELAXED); }
  static void rest(){
#ifdef __aarch64__
    __asm__ volatile("yield");
#endif
  }
  void lock(){ for(int i=0;i<100;i++){ if(take())return; rest(); } while(__atomic_exchange_n(&v,2,__ATOMIC_ACQUIRE))syscall(98,&v,128,2,nullptr,nullptr,0); } // FUTEX_WAIT_PRIVATE
  void unlock(){ if(__atomic_exchange_n(&v,0,__ATOMIC_RELEASE)==2)syscall(98,&v,129,1,nullptr,nullptr,0); } }; // FUTEX_WAKE_PRIVATE
