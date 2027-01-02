// NFC: libnfc_hal_impl_msh.z.so, which libnfc_vendor_adaptor.z.so loads inside nfc_host for the chip "msh"; libvendor_ext_nfc_service.z.so (chip.cc) names the chip.
// Implements the functions of OpenHarmony's adaptor (drivers_peripheral/nfc/vendor_adaptor, Apache 2.0).
// The chip is made up by Droidmony (shared's Nci.kt): one end of a stream that carries NCI packets goes over MSHDISP to the app.
#include "link.h"
#include "ohos.h"
#include <pthread.h>
#define LOG(l,...) HiLogPrint(3,l,0xD000306,"mshnfc",__VA_ARGS__)
enum { OPENED, CLOSED, READY };
typedef void Event(uint8_t,uint8_t); typedef void Data(uint16_t,uint8_t*);
static pthread_mutex_t lk=PTHREAD_MUTEX_INITIALIZER,wlk=PTHREAD_MUTEX_INITIALIZER;
static Event*event; static Data*data; static int fd=-1; static pthread_t rd; static bool rd_on;
static bool all(int s,uint8_t*b,int n){ while(n>0){ int k=read(s,b,n); if(k<0&&errno==EINTR)continue; if(k<=0)return false; b+=k; n-=k; } return true; }
static void*reader(void*p){ int s=(int)(long)p; uint8_t b[258]; while(all(s,b,3)&&all(s,b+3,b[2])){ pthread_mutex_lock(&lk); Data*cb=data; pthread_mutex_unlock(&lk); if(!cb)break; cb(b[2]+3,b); } return nullptr; }
static void*tell(void*p){ pthread_mutex_lock(&lk); Event*cb=event; pthread_mutex_unlock(&lk); if(cb)cb((uint8_t)(long)p,0); return nullptr; }
// the answer comes from another thread, as a chip's would: HarmonyOS still holds its locks here
static int later(long e){ pthread_t t; if(pthread_create(&t,nullptr,tell,(void*)e))return 1; pthread_detach(t); return 0; }
static void shut(){ pthread_mutex_lock(&lk); int s=fd; fd=-1; bool join=rd_on; rd_on=false; pthread_t t=rd; if(s>=0)shutdown(s,SHUT_RDWR); pthread_mutex_unlock(&lk); if(join)pthread_join(t,nullptr); pthread_mutex_lock(&wlk); pthread_mutex_unlock(&wlk); if(s>=0)close(s); }
EXPORT int phNxpNciHal_open(Event*e,Data*d){
  shut(); pthread_mutex_lock(&lk); event=e; data=d; pthread_mutex_unlock(&lk); int p[2]; if(socketpair(AF_UNIX,SOCK_STREAM|SOCK_CLOEXEC,0,p))return 1;
  int s=d_connect(); DMsg m; memset(&m,0,D_HEAD); m.type=D_NFC; bool ok=s>=0&&d_send(s,m,D_HEAD,&p[1],1); close(p[1]); if(s>=0)close(s);
  pthread_t t; if(!ok||pthread_create(&t,nullptr,reader,(void*)(long)p[0])){ LOG(6,"no connection to Droidmony: %{public}d",errno); close(p[0]); return 1; }
  pthread_mutex_lock(&lk); fd=p[0]; rd=t; rd_on=true; pthread_mutex_unlock(&lk); return later(OPENED); }
EXPORT int phNxpNciHal_write(uint16_t n,const uint8_t*b){ if(!b)return 1; pthread_mutex_lock(&wlk); pthread_mutex_lock(&lk); int s=fd; pthread_mutex_unlock(&lk); if(s<0){ pthread_mutex_unlock(&wlk); return 1; }
  uint16_t off=0; while(off<n){ ssize_t k=send(s,b+off,n-off,MSG_NOSIGNAL); if(k<0&&errno==EINTR)continue; if(k<=0){ pthread_mutex_unlock(&wlk); return 1; } off+=(uint16_t)k; } pthread_mutex_unlock(&wlk); return 0; }
EXPORT int phNxpNciHal_core_initialized(uint16_t,uint8_t*){ return later(READY); }
EXPORT int phNxpNciHal_pre_discover(){ return 0; } // no word of it: HarmonyOS has gone on by then, and an event would upset its count of open commands
EXPORT int phNxpNciHal_close(bool){ shut(); return later(CLOSED); }
EXPORT int phNxpNciHal_control_granted(){ return 0; }
EXPORT int phNxpNciHal_power_cycle(){ pthread_mutex_lock(&lk); Event*e=event; Data*d=data; pthread_mutex_unlock(&lk); return e&&d?phNxpNciHal_open(e,d):1; }
EXPORT int phNxpNciHal_ioctl(long,void*){ return 1; }
EXPORT void phNxpNciHal_getVendorConfig_1_2(void*){} // all zero
EXPORT void phNxpNciHal_do_factory_reset(){}
EXPORT int phNxpNciHal_configDiscShutdown(){ return 0; }
