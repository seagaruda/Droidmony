// Bluetooth: replaces /vendor/lib64/libbt_vendor.z.so, dlopen'd by libhci_interface_service_1.0.z.so inside blue_host.
// Implements OpenHarmony's C vendor interface (drivers_peripheral/bluetooth/hci/hdi_service/implement/ohos_bt_vendor_lib.h, Apache 2.0).
// The chip is made up by Droidmony (shared's Hci.kt): one end of a stream that carries HCI packets (H4) goes to HarmonyOS, the other one over MSHDISP to the app.
#include "link.h"
#include "ohos.h"
#define LOG(l,...) HiLogPrint(3,l,0xD000105,"mshbt",__VA_ARGS__)
enum { POWER_ON, POWER_OFF, CHANNEL_OPEN, CHANNEL_CLOSE, INIT, GET_LPM_TIMER, LPM_ENABLE, LPM_DISABLE, WAKEUP_LOCK, WAKEUP_UNLOCK, EVENT_CALLBACK };
struct Callbacks { size_t size; void (*init)(int result); void*(*alloc)(int); void (*dealloc)(void*); size_t (*xmit)(uint16_t,void*); };
struct Vendor { size_t size; int (*init)(const Callbacks*,unsigned char*); int (*op)(int,void*); void (*close)(void); };
static_assert(sizeof(Vendor)==0x20);
static const Callbacks*cb; static int ours=-1;
static void shut(){ if(ours>=0){ close(ours); ours=-1; } }
static int open_channel(int*to){
  shut(); int p[2]; if(socketpair(AF_UNIX,SOCK_STREAM|SOCK_CLOEXEC,0,p))return -1;
  int s=d_connect(); DMsg m; memset(&m,0,D_HEAD); m.type=D_BT; bool ok=s>=0&&d_send(s,m,D_HEAD,&p[1],1); close(p[1]); if(s>=0)close(s);
  if(!ok){ LOG(6,"no connection to Droidmony: %{public}d",errno); close(p[0]); return -1; }
  ours=p[0]; to[0]=ours; return 1; }
static int bt_init(const Callbacks*c,unsigned char*){ cb=c; return 0; }
static int bt_op(int op,void*p){
  switch(op){
    case CHANNEL_OPEN: return p?open_channel((int*)p):-1;
    case CHANNEL_CLOSE: shut(); return 0;
    case INIT: if(cb&&cb->init)cb->init(0); return 0;
    case GET_LPM_TIMER: if(p)*(uint32_t*)p=0; return 0; } // there is no chip to put to sleep
  return 0; }
static void bt_close(){ shut(); cb=nullptr; }
EXPORT const Vendor BLUETOOTH_VENDOR_LIB_INTERFACE={sizeof(Vendor),bt_init,bt_op,bt_close};
