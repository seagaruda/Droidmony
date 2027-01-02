// Sound for Bluetooth headphones: replaces /vendor/lib64/libbluetooth_audio_session.z.so, used by libhdi_audio_bluetooth.z.so inside a2dp_host (drivers_peripheral/bluetooth/audio, Apache 2.0).
// Huawei's hands the samples to the Bluetooth service, which packs them for the radio. Android has the headphones here: so they go to it as they are, like those for the loudspeaker.
#include <errno.h>
#include <stdint.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include "audio_vdi/audio_types_vdi.h"
#include "ohos.h"
#include <pthread.h>
#define EXPORT extern "C" __attribute__((visibility("default")))
#define LOG(l,...) HiLogPrint(3,l,0xD001400,"mshbtaudio",__VA_ARGS__)
typedef uint8_t u8; typedef uint32_t u32; typedef uint64_t u64; typedef int32_t i32; typedef int64_t i64;
static int bytes_of(AudioFormatVdi f){ return f==AUDIO_VDI_FORMAT_TYPE_PCM_16_BIT?2:f==AUDIO_VDI_FORMAT_TYPE_PCM_24_BIT?3:f==AUDIO_VDI_FORMAT_TYPE_PCM_32_BIT?4:0; }
static i64 ns(){ timespec t; clock_gettime(CLOCK_MONOTONIC,&t); return t.tv_sec*1000000000ll+t.tv_nsec; }
#include "pcm.h"
enum State:uint8_t { INVALID, IDLE, STARTING, STARTED }; enum Mixer:uint8_t { NONE, READY, NORMAL };
static pthread_mutex_t m=PTHREAD_MUTEX_INITIALIZER; static Pcm pcm; static AudioSampleAttributesVdi at; static bool up=false,run=false; static i64 retry=0,clock_=0;
struct Lock{ Lock(){ pthread_mutex_lock(&m); } ~Lock(){ pthread_mutex_unlock(&m); } };
static bool stop(){ Lock l; if(pcm.fd>=0){ pcm.drop(); pcm.shut(); LOG(5,"stops"); } __atomic_store_n(&run,false,__ATOMIC_RELEASE); return true; }

// Android's volume is the upper limit, HarmonyOS' a part of it
static bool put(const u8*p,u32 frames){ static u8 o[7680]; const int b=bytes_of(at.format); const u32 most=sizeof o/pcm.fb; while(frames){ const i64 v=__atomic_load_n(&pcm.r->loud,__ATOMIC_RELAXED); if(v>=127)return pcm.write(p,frames); const u32 k=frames<most?frames:most,n=k*at.channelCount;
    for(u32 i=0;i<n;i++){ i32 x=0; memcpy((u8*)&x+4-b,p+i*b,b); x=(i32)(x*v/127); memcpy(o+i*b,(u8*)&x+4-b,b); } if(!pcm.write(o,k))return false; p+=k*pcm.fb; frames-=k; } return true; }

EXPORT bool SetUp(){ __atomic_store_n(&up,true,__ATOMIC_RELEASE); return true; }
EXPORT void TearDown(){ stop(); __atomic_store_n(&up,false,__ATOMIC_RELEASE); }
EXPORT State GetState(){ return __atomic_load_n(&run,__ATOMIC_ACQUIRE)?STARTED:__atomic_load_n(&up,__ATOMIC_ACQUIRE)?IDLE:INVALID; }
EXPORT State GetRealState(){ return GetState(); }
EXPORT Mixer GetRenderMixerState(){ return __atomic_load_n(&run,__ATOMIC_ACQUIRE)?NORMAL:__atomic_load_n(&up,__ATOMIC_ACQUIRE)?READY:NONE; }
EXPORT bool StartPlaying(uint32_t rate,uint32_t channels,uint32_t format){ Lock l;
  if(!rate||!channels||!bytes_of((AudioFormatVdi)format))return false;
  if(__atomic_load_n(&run,__ATOMIC_ACQUIRE)){
    if(rate==at.sampleRate&&channels==at.channelCount&&(AudioFormatVdi)format==at.format)return true;
    if(pcm.fd>=0){ pcm.drop(); pcm.shut(); }
  }
  memset(&at,0,sizeof at); at.sampleRate=rate; at.channelCount=channels; at.format=(AudioFormatVdi)format;
  bool ok=pcm.open_(at); LOG(5,"starts: %{public}u Hz, %{public}u channels, format %{public}u, %{public}d",rate,channels,format,ok); retry=ok?0:ns()+500000000; clock_=ns(); __atomic_store_n(&run,true,__ATOMIC_RELEASE); return true; }
EXPORT bool SuspendPlaying(){ return stop(); }
EXPORT bool StopPlaying(){ return stop(); }
// Without Android's stream the time passes all the same, and it is opened anew every half second
EXPORT size_t WriteFrame(const void*p,size_t n){ if(!p)return 0; timespec x;
  { Lock l; if(!__atomic_load_n(&run,__ATOMIC_ACQUIRE))return 0; int b=bytes_of(at.format); if(!b||!at.channelCount||!at.sampleRate)return 0; u32 c=(u32)(n/(at.channelCount*b)); if(pcm.fd<0&&ns()>retry&&!pcm.open_(at))retry=ns()+500000000;
    if(pcm.fd>=0&&put((const u8*)p,c))return n;
    pcm.shut(); i64 t=ns(); if(retry<t)retry=t+500000000; if(clock_<t-200000000)clock_=t; clock_+=(i64)c*1000000000/at.sampleRate; x={(time_t)(clock_/1000000000),(long)(clock_%1000000000)}; }
  clock_nanosleep(CLOCK_MONOTONIC,TIMER_ABSTIME,&x,nullptr); return n; }
EXPORT bool GetLatency(uint32_t&ms){ Lock l; ms=pcm.delay(); return true; }
// No second way in shared memory, no microphone, no hearing aids
#define NO(Kind,Get,What) EXPORT bool SetUp##Kind(){ return false; } EXPORT void TearDown##Kind(){} EXPORT State Get(){ return INVALID; } EXPORT bool Start##What(){ return false; } EXPORT bool Suspend##What(){ return false; } EXPORT bool Stop##What(){ return false; }
NO(Capture,GetCaptureState,Capture) NO(HearingAid,GetHearingAidState,HearingAid)
EXPORT size_t ReadFrame(void*,size_t){ return 0; } EXPORT size_t WriteFrameHearingAid(const void*,size_t){ return 0; }
EXPORT bool FastSetUp(){ return false; } EXPORT void FastTearDown(){} EXPORT State FastGetState(){ return INVALID; } EXPORT bool FastStartPlaying(uint32_t,uint32_t,uint32_t){ return false; } EXPORT bool FastSuspendPlaying(){ return false; } EXPORT bool FastStopPlaying(){ return false; }
EXPORT int32_t FastReqMmapBuffer(int32_t){ return -1; } EXPORT void FastReadMmapPosition(int64_t&s,int64_t&n,uint64_t&f){ s=n=0; f=0; } EXPORT bool FastGetLatency(uint32_t&){ return false; }
// The other library in this host tells of the Bluetooth service's sessions (libbluetooth_audio_session_service_2.0.z.so): nobody here needs them
struct Shared{ void*a=nullptr,*b=nullptr; ~Shared(){} };
__attribute__((visibility("default"))) Shared session(const void*) asm("_ZN4OHOS9bluetooth5audio29BluetoothAudioSessionInstance18GetSessionInstanceERKNS_3HDI9Bluetooth4A2dp4V2_011SessionTypeE"); Shared session(const void*){ return {}; }
EXPORT void started(void*,void*,void*,const void*) asm("_ZN4OHOS9bluetooth5audio21BluetoothAudioSession16OnSessionStartedENS_4sptrINS_3HDI9Bluetooth4A2dp4V2_023IBluetoothAudioCallbackEEENSt3__h10shared_ptrINS4_4Base14SharedMemQueueIhEEEERKNS7_18StartSessionParamsE"); void started(void*,void*,void*,const void*){}
EXPORT void ended(void*) asm("_ZN4OHOS9bluetooth5audio21BluetoothAudioSession14OnSessionEndedEv"); void ended(void*){}
EXPORT void reported(void*,bool,const void*) asm("_ZN4OHOS9bluetooth5audio21BluetoothAudioSession19ReportControlStatusEbRKNS_3HDI9Bluetooth4A2dp4V2_06StatusE"); void reported(void*,bool,const void*){}
