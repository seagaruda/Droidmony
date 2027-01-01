// libwpa.z.so, the part of HarmonyOS that logs in to a Wi-Fi network (wpa_supplicant's place).
// Reflects Android's current Wi-Fi state, returns system scan results from /dev/msh/wifi_scan, and optionally asks Android to switch networks via D_WIFI when Shizuku is ready.
#include "air.h"
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/ioctl.h>
#include <sys/eventfd.h>
#include <poll.h>
#include <stdarg.h>
extern "C" void WpaEventReport(const char*ifname,uint32_t event,void*data);
#define PUB extern "C" __attribute__((visibility("default")))
enum{ DISCONNECT=0,CONNECT=1,STATE=3,REJECT=5 }; enum{ OFF=0,INACTIVE=2,SCANNING=3,ASSOCIATING=5,ASSOCIATED=6,HANDSHAKE=7,COMPLETED=9 };
struct Net{ bool used,enabled; char ssid[33],bssid[18],key[24],psk[65]; };
static Net net[64]; static int want=-1,cur=-1,sock=-1,wake_fd=-1; static bool want_switch,left_cur,have,stop; static Air now; static const char IF[]="wlan0";
static pthread_mutex_t mu=PTHREAD_MUTEX_INITIALIZER;
static void wake_follow(){ if(wake_fd>=0){ uint64_t one=1; ssize_t r=write(wake_fd,&one,sizeof one); (void)r; } }
static void drain_wake(){ if(wake_fd>=0){ uint64_t x; while(read(wake_fd,&x,sizeof x)>0){} } }
static void carrier(bool on){ int s=socket(AF_INET,SOCK_DGRAM|SOCK_CLOEXEC,0); struct{ char n[16]; int v; char pad[20]; } r={}; memcpy(r.n,IF,6); r.v=on; ioctl(s,0x89f0,&r); close(s); } // runtime/net.cc: the interface has a link
static void state(int st,int id,const Air&a){ struct{ int st; uint8_t bssid[6]; int id; uint8_t ssid[132]; } e={}; e.st=st; e.id=id; memcpy(e.bssid,a.bssid,6); strcpy((char*)e.ssid,a.ssid); WpaEventReport(IF,STATE,&e); }
static void lost(int reason,bool own){ if(cur<0)return; struct{ uint8_t bssid[6]; int why,own; } e={}; memcpy(e.bssid,now.bssid,6); e.why=reason; e.own=own; int id=cur; cur=-1; carrier(false); WpaEventReport(IF,DISCONNECT,&e); state(OFF,id,now); }
static bool is_hex(char ch){ return (ch>='0'&&ch<='9')||(ch>='a'&&ch<='f')||(ch>='A'&&ch<='F'); }
static void parse_secret(char*o,size_t n,const char*v){
  if(!o||!n)return; o[0]=0; if(!v)return;
  size_t l=strlen(v);
  while(l>0&&(v[l-1]=='\r'||v[l-1]=='\n'||v[l-1]==' '))l--;
  if(l>=2&&v[0]=='"'&&v[l-1]=='"'){ v++; l-=2; if(l>=n)l=n-1; memcpy(o,v,l); o[l]=0; return; }
  if(l==64&&n>=65){ bool all_hex=true; for(size_t i=0;i<64;i++)if(!is_hex(v[i])){ all_hex=false; break; } if(all_hex){ memcpy(o,v,64); o[64]=0; } }
}
static bool has_real_secret(const Net&x){ return x.psk[0]&&strcmp(x.psk,"msh-no-password")!=0; }
static int net_sec(const Net&x){
  if(strstr(x.key,"SAE"))return 4;
  if(strstr(x.key,"OWE"))return 6;
  if(strstr(x.key,"EAP")||strstr(x.key,"IEEE8021X"))return 3;
  if(strstr(x.key,"WEP"))return 1;
  if(strstr(x.key,"PSK"))return 2;
  if(strstr(x.key,"NONE"))return x.psk[0]?1:0;
  Air aps[WIFI_MAX_APS]; int n=air_scan(aps,WIFI_MAX_APS);
  for(int i=0;i<n;i++)if(!strcmp(aps[i].ssid,x.ssid))return aps[i].sec;
  return x.psk[0]?2:0;
}
static const char*scan_flags(int s){ return s==0?"[ESS]":s==6?"[OWE-CCMP][ESS]":s==4?"[WPA2-SAE-CCMP][ESS]":(s==3||s==5||s==9)?"[WPA2-EAP-CCMP][ESS]":s==1?"[WEP][ESS]":"[WPA2-PSK-CCMP][ESS]"; }
static void join(int id,bool allow_switch){
  Net target;
  pthread_mutex_lock(&mu);
  bool valid=id>=0&&id<64&&net[id].used;
  if(valid)target=net[id];
  pthread_mutex_unlock(&mu);
  if(!valid)return;
  drain_wake();
  Air a=air();
  if(!(a.on&&!strcmp(a.ssid,target.ssid))){
    Air x={}; strcpy(x.ssid,target.ssid); parse_bssid(target.bssid,x.bssid);
    state(ASSOCIATING,id,x);
    int r=allow_switch?wifi_cmd(WIFI_OP_CONNECT,net_sec(target),target.ssid,target.bssid,target.psk,12500,wake_fd):WIFI_RES_FAIL;
    a=air();
    if(r!=WIFI_RES_OK||!a.on||strcmp(a.ssid,target.ssid)){
      struct{ uint8_t bssid[6]; int code,timeout; } e={}; memcpy(e.bssid,x.bssid,6); e.code=1; e.timeout=r==WIFI_RES_FAIL?1:0;
      WpaEventReport(IF,REJECT,&e); state(OFF,id,x); return;
    }
    now=a;
  } else {
    now=a; state(ASSOCIATING,id,a);
  }
  usleep(20000); state(ASSOCIATED,id,a); state(HANDSHAKE,id,a); carrier(true); cur=id; left_cur=false; state(COMPLETED,id,a);
  struct{ uint8_t bssid[6]; int id; } e={}; memcpy(e.bssid,a.bssid,6); e.id=id; WpaEventReport(IF,CONNECT,&e);
}
/// Does what was asked for and follows Android: events are sent from here, never from inside a command.
static void*follow(void*){
  for(int k=0;!stop;k++){
    pollfd pfd={wake_fd,POLLIN,0};
    poll(&pfd,wake_fd>=0?1:0,50);
    drain_wake();
    if(stop)break;
    pthread_mutex_lock(&mu); int w=want; bool sw=want_switch; want=-1; want_switch=false; pthread_mutex_unlock(&mu);
    if(w==-2)lost(3,true);
    else if(w>=0){ if(cur>=0&&cur!=w)lost(3,true); if(cur!=w)join(w,sw); }
    if(cur>=0&&k%20==0){
      Air a=air();
      if(!a.on||strcmp(a.ssid,now.ssid))lost(3,false);
      else { if(memcmp(a.bssid,now.bssid,6)){ struct{ uint8_t b[6]; char why[32]; } e={}; memcpy(e.b,a.bssid,6); strcpy(e.why,"ASSOC_COMPLETE"); WpaEventReport(IF,2,&e); } now=a; }
    } else if(cur<0&&!left_cur&&k%20==0){
      Air a=air();
      if(a.on){
        int match=-1;
        pthread_mutex_lock(&mu);
        for(int i=0;i<64;i++)if(net[i].used&&net[i].enabled&&!strcmp(net[i].ssid,a.ssid)){ match=i; break; }
        pthread_mutex_unlock(&mu);
        if(match>=0)join(match,false);
      }
    }
  }
  return 0;
}
static void ask(int w,bool sw=false){ pthread_mutex_lock(&mu); want=w; want_switch=sw; pthread_mutex_unlock(&mu); wake_follow(); }
static const char*lock(int s){ return s==0?"NONE":s==4?"SAE":s==3?"WPA2/IEEE 802.1X/EAP":s==6?"OWE":"WPA2-PSK"; }
static bool is(const char*&c,const char*w){ size_t n=strlen(w); if(strncmp(c,w,n)||(c[n]&&c[n]!=' '))return false; c+=n; while(*c==' ')c++; return true; }
static int id_of(const char*c){ int i=atoi(c); return i>=0&&i<64&&net[i].used?i:-1; }
static void unquote(char*o,size_t n,const char*v){ size_t l=strlen(v); if(l>=2&&*v=='"'&&v[l-1]=='"'){ v++; l-=2; if(l>=n)l=n-1; memcpy(o,v,l); o[l]=0; return; } size_t k=0; for(;k+1<n&&v[2*k]&&v[2*k+1];k++){ unsigned x; if(sscanf(v+2*k,"%2x",&x)!=1)break; o[k]=(char)x; } o[k]=0; }
// The interfaces beside wlan0, for connections from device to device: they can be set up, and nobody is ever in reach. When already the setting up fails, HarmonyOS 7.0.0.130 begins again at once, 25 times a second.
static int other(const char*c,char*o,size_t n){ if(is(c,"STATUS"))return snprintf(o,n,"wpa_state=DISCONNECTED\np2p_device_address=02:6d:73:68:00:03\naddress=02:6d:73:68:00:03\n"); if(is(c,"LIST_NETWORKS"))return snprintf(o,n,"network id / ssid / bssid / flags\n");
  static const char*const fine[]={"SET","P2P_SET","P2P_FLUSH","P2P_SERVICE_FLUSH","P2P_SERV_DISC_EXTERNAL","P2P_STOP_FIND","REMOVE_NETWORK","DRIVER"}; for(const char*w:fine)if(is(c,w))return snprintf(o,n,"OK\n"); return snprintf(o,n,"FAIL\n"); }
static int answer(const char*c,char*o,size_t n){ Air a=now; if(!strncmp(c,"IFNAME=",7)){ if(strncmp(c+7,"wlan0 ",6)){ c=strchr(c,' '); return other(c?c+1:"",o,n); } c+=13; }
  if(is(c,"PING"))return snprintf(o,n,"PONG\n"); if(is(c,"TERMINATE")){ stop=true; wake_follow(); return snprintf(o,n,"OK\n"); }
  if(is(c,"INTERFACE_ADD")){ have=true; return snprintf(o,n,"OK\n"); } if(is(c,"INTERFACE_REMOVE")){ if(!strncmp(c,IF,5)){ ask(-2); have=false; } return snprintf(o,n,"OK\n"); }
  if(is(c,"STATUS")){ if(cur<0)return snprintf(o,n,"wpa_state=DISCONNECTED\naddress=02:6d:73:68:00:02\n"); return snprintf(o,n,"bssid=%02x:%02x:%02x:%02x:%02x:%02x\nfreq=%d\nssid=%s\nid=%d\nmode=station\npairwise_cipher=CCMP\ngroup_cipher=CCMP\nkey_mgmt=%s\nwpa_state=COMPLETED\naddress=02:6d:73:68:00:02\n",a.bssid[0],a.bssid[1],a.bssid[2],a.bssid[3],a.bssid[4],a.bssid[5],a.freq,a.ssid,cur,lock(a.sec)); }
  if(is(c,"SIGNAL_POLL")){ a=air(); return snprintf(o,n,"RSSI=%d\nLINKSPEED=%d\nNOISE=-95\nFREQUENCY=%d\nWIDTH=80 MHz\n",a.rssi,a.speed,a.freq); }
  if(is(c,"ADD_NETWORK")){ pthread_mutex_lock(&mu); for(int i=0;i<64;i++)if(!net[i].used){ net[i]={}; net[i].used=true; pthread_mutex_unlock(&mu); return snprintf(o,n,"%d\n",i); } pthread_mutex_unlock(&mu); return snprintf(o,n,"FAIL\n"); }
  if(is(c,"SET_NETWORK")){ int i=id_of(c); if(i<0)return snprintf(o,n,"FAIL\n"); if((c=strchr(c,' '))){ while(*c==' ')c++; pthread_mutex_lock(&mu);
    if(is(c,"ssid"))unquote(net[i].ssid,33,c);
    else if(is(c,"bssid")){ size_t l=strlen(c); while(l>0&&(c[l-1]=='\r'||c[l-1]=='\n'||c[l-1]==' '))l--; if(!l||(l==3&&!strncmp(c,"any",3)))net[i].bssid[0]=0; else { if(l>17)l=17; memcpy(net[i].bssid,c,l); net[i].bssid[l]=0; } }
    else if(is(c,"key_mgmt")){ size_t l=strlen(c); while(l>0&&(c[l-1]=='\r'||c[l-1]=='\n'||c[l-1]==' '))l--; if(l>23)l=23; memcpy(net[i].key,c,l); net[i].key[l]=0; }
    else if(is(c,"psk")||is(c,"sae_password")||is(c,"wep_key0"))parse_secret(net[i].psk,sizeof net[i].psk,c);
    pthread_mutex_unlock(&mu); } return snprintf(o,n,"OK\n"); }
  if(is(c,"GET_NETWORK")){ int i=id_of(c); if(i<0||!(c=strchr(c,' ')))return snprintf(o,n,"FAIL\n"); while(*c==' ')c++; if(is(c,"ssid"))return snprintf(o,n,"\"%s\"",net[i].ssid); if(is(c,"key_mgmt"))return snprintf(o,n,"%s",net[i].key[0]?net[i].key:"NONE"); return snprintf(o,n,"*"); }
  if(is(c,"LIST_NETWORKS")){ int k=snprintf(o,n,"network id / ssid / bssid / flags\n"); pthread_mutex_lock(&mu); for(int i=0;i<64&&k<(int)n-128;i++)if(net[i].used)k+=snprintf(o+k,n-k,"%d\t%s\t%s\t%s\n",i,net[i].ssid,net[i].bssid[0]?net[i].bssid:"any",i==cur?"[CURRENT]":net[i].enabled?"":"[DISABLED]"); pthread_mutex_unlock(&mu); return k; }
  bool sel=is(c,"SELECT_NETWORK"); if(sel||is(c,"ENABLE_NETWORK")){ int i=id_of(c); if(i<0)return snprintf(o,n,"FAIL\n");
    if(sel){ pthread_mutex_lock(&mu); for(int k=0;k<64;k++)if(net[k].used)net[k].enabled=(k==i); pthread_mutex_unlock(&mu); left_cur=false; ask(i,true); }
    else { bool real; pthread_mutex_lock(&mu); net[i].enabled=true; real=has_real_secret(net[i]); pthread_mutex_unlock(&mu); if(cur<0||real){ left_cur=false; ask(i,real); } }
    return snprintf(o,n,"OK\n"); }
  bool gone=is(c,"REMOVE_NETWORK"); if(gone||is(c,"DISABLE_NETWORK")){ bool all=!strncmp(c,"all",3); int i=all?-1:id_of(c); bool drop=false;
    pthread_mutex_lock(&mu); for(int k=0;k<64;k++)if(all||k==i){ if(k==cur)drop=true; net[k].enabled=false; if(gone)net[k].used=false; } pthread_mutex_unlock(&mu);
    if(drop){ left_cur=true; ask(-2); }
    return snprintf(o,n,"OK\n"); }
  if(is(c,"DISCONNECT")){ left_cur=true; ask(-2); return snprintf(o,n,"OK\n"); }
  if(is(c,"RECONNECT")||is(c,"REASSOCIATE")){ left_cur=false; if(cur<0){ int found=-1; pthread_mutex_lock(&mu); for(int i=0;i<64;i++)if(net[i].used&&net[i].enabled){ found=i; break; } pthread_mutex_unlock(&mu); if(found>=0)ask(found,true); } return snprintf(o,n,"OK\n"); }
  if(is(c,"SCAN_RESULTS")){ Air aps[WIFI_MAX_APS]; int count=air_scan(aps,WIFI_MAX_APS); int k=snprintf(o,n,"bssid / frequency / signal level / flags / ssid\n");
    for(int i=0;i<count&&k<(int)n-128;i++)k+=snprintf(o+k,n-k,"%02x:%02x:%02x:%02x:%02x:%02x\t%d\t%d\t%s\t%s\n",aps[i].bssid[0],aps[i].bssid[1],aps[i].bssid[2],aps[i].bssid[3],aps[i].bssid[4],aps[i].bssid[5],aps[i].freq,aps[i].rssi,scan_flags(aps[i].sec),aps[i].ssid);
    return k; }
  if(is(c,"GET"))return is(c,"country")?snprintf(o,n,"CN"):snprintf(o,n,"FAIL\n"); if(is(c,"GET_CONNECTION_CAPABILITY"))return snprintf(o,n,"\n"); if(is(c,"GET_REQUIRE_PMF"))return snprintf(o,n,"%d\n",a.sec==4||a.sec==6);
  if(!strncmp(c,"P2P_",4)||!strncmp(c,"WPS_",4)||!strncmp(c,"GET_",4))return snprintf(o,n,"FAIL\n"); return snprintf(o,n,"OK\n"); }
PUB int wpa_main(int argc,char**argv){ const char*path="/data/service/el1/public/wifi/sockets/wpa/wlan0"; for(int i=0;i<argc;i++)if(argv[i]&&!strncmp(argv[i],"-g@abstract:",12))path=argv[i]+12; // as the service starts it
  stop=false; cur=want=-1; want_switch=left_cur=false; memset(net,0,sizeof net); wake_fd=eventfd(0,EFD_CLOEXEC|EFD_NONBLOCK);
  sockaddr_un u={}; u.sun_family=AF_UNIX; strncpy(u.sun_path+1,path,sizeof u.sun_path-2); /* the caller names it in full length */ sock=socket(AF_UNIX,SOCK_DGRAM|SOCK_CLOEXEC,0); if(bind(sock,(sockaddr*)&u,sizeof u)){ LOG("the login part cannot listen"); close(sock); sock=-1; if(wake_fd>=0){ close(wake_fd); wake_fd=-1; } return -1; }
  pthread_t t; pthread_create(&t,0,follow,0); LOG("the pretended Wi-Fi login is ready"); static char in[4096],out[16384];
  while(!stop){ sockaddr_un f; socklen_t l=sizeof f; ssize_t n=recvfrom(sock,in,sizeof in-1,0,(sockaddr*)&f,&l); if(n<0)continue; in[n]=0; int k=answer(in,out,sizeof out); if(k<0)k=0; if(k>(int)sizeof out)k=sizeof out; sendto(sock,out,k,0,(sockaddr*)&f,l); }
  wake_follow(); pthread_join(t,0); lost(3,true); close(sock); sock=-1; if(wake_fd>=0){ close(wake_fd); wake_fd=-1; } return 0; }
#include "ap.h"
