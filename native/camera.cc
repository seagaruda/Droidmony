// libcam.so: this phone's cameras for HarmonyOS (drivers/camera/camera.cc is the other end). Android's Camera2 takes the pictures; the look chosen in Droidmony is laid over them here.
// Back camera: the logical one, which changes between ultra wide, wide and tele by itself as the zoom goes on; the one with the most lenses that opens.
#include "disp.h"
#include "cam.h"
#include <android/bitmap.h>
#include <android/log.h>
#include <camera/NdkCameraManager.h>
#include <camera/NdkCameraDevice.h>
#include <camera/NdkCameraCaptureSession.h>
#include <camera/NdkCameraMetadataTags.h>
#include <media/NdkImageReader.h>
#include "merge.h"
#include <arm_neon.h>
#include <jni.h>
#include <linux/futex.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>
#define LOG(...) __android_log_print(ANDROID_LOG_INFO,"msh",__VA_ARGS__)
inline void*operator new(size_t,void*p) noexcept { return p; }
static i64_ ns(){ timespec t; clock_gettime(CLOCK_MONOTONIC,&t); return t.tv_sec*1000000000ll+t.tv_nsec; }
// ---- the look ----
// Droidmony writes camera.look (17 x 17 x 17 colours, droidmony/Look.kt); no file: the camera is switched off. A look moves brightness by brightness and colour by colour and brightness.
// In and out as YUV: in BT.601 with all 256 steps (Camera2), out BT.709 with 16..235 (what HarmonyOS' drawing and film expect).
#include "camera_yuv.h"
static pthread_rwlock_t readers=PTHREAD_RWLOCK_INITIALIZER;
static Table*T; static pthread_mutex_t tl=PTHREAD_MUTEX_INITIALIZER; static char look[256];
static int lies=-1,lay0=-1; static bool folds,tablet; // degrees Android has turned the screen by; -1: HarmonyOS for phones, which turns by itself; -2: HarmonyOS for folding phones on one that does not fold, which lies on its side (90) when unfolded; -3: the same, but it stands when unfolded. folds: HarmonyOS is one for folding phones. tablet: HarmonyOS for one, which takes its cameras for built in upright and turns their picture by a quarter, as it lies on its side
static bool over(){ return folds?lies==270:lay0>=0&&lies>=0&&lies!=lay0; }
extern "C" __attribute__((visibility("default"))) void Java_moe_n4tsu_ash_Main_lies(JNIEnv*,jclass,jint a,jboolean t){ tablet=t; lies=a; }
static JavaVM*jvm; static jclass main_cls; static jmethodID torch_mid;
extern "C" __attribute__((visibility("default"))) void Java_moe_n4tsu_ash_Main_cameras(JNIEnv*e,jclass cls,jstring path){ const char*p=e->GetStringUTFChars(path,nullptr); snprintf(look,sizeof look,"%s",p); e->ReleaseStringUTFChars(path,p); if(!jvm)e->GetJavaVM(&jvm); if(!main_cls)main_cls=(jclass)e->NewGlobalRef(cls); if(main_cls&&!torch_mid)torch_mid=e->GetStaticMethodID(main_cls,"torch","(IF)I"); }
static int torch_set(int cam,float level){ if(!jvm||!main_cls||!torch_mid)return -1; JNIEnv*e=nullptr; bool att=false; jint st=jvm->GetEnv((void**)&e,JNI_VERSION_1_6); if(st==JNI_EDETACHED){ if(jvm->AttachCurrentThread(&e,nullptr)||!e)return -1; att=true; } else if(st!=JNI_OK||!e)return -1; int r=(int)e->CallStaticIntMethod(main_cls,torch_mid,(jint)cam,(jfloat)level); if(e->ExceptionCheck()){ e->ExceptionClear(); r=-1; } if(att)jvm->DetachCurrentThread(); return r; }
static float cl(float v){ return v<0?0:v>1?1:v; }
static void through(const u8*t,float*c){ float p[3]; int i[3]; for(int k=0;k<3;k++){ p[k]=cl(c[k])*16; i[k]=(int)p[k]; if(i[k]>15)i[k]=15; p[k]-=(float)i[k]; } for(int k=0;k<3;k++){ float v=0; for(int n=0;n<8;n++){ int r=i[0]+(n&1),g=i[1]+(n>>1&1),b=i[2]+(n>>2); v+=t[4*((b*17+g)*17+r)+k]*((n&1)?p[0]:1-p[0])*((n&2)?p[1]:1-p[1])*((n&4)?p[2]:1-p[2]); } c[k]=v/255; } }
static bool table(){ struct stat q; if(stat(look,&q)||q.st_size<17*17*17*4)return false; i64_ stamp=q.st_mtim.tv_sec*1000000000ll+q.st_mtim.tv_nsec; pthread_mutex_lock(&tl); if(T&&T->stamp==stamp){ pthread_mutex_unlock(&tl); return true; } u8*t=(u8*)malloc(17*17*17*4); FILE*f=fopen(look,"rb"); bool ok=t&&f&&fread(t,17*17*17*4,1,f)==1; if(f)fclose(f);
  if(ok){ static Table two[2]; Table*n=T==two?two+1:two; for(int y=0;y<256;y++){ float c[3]={y/255.f,y/255.f,y/255.f}; through(t,c); n->y[y]=(u8)(16.5f+219*cl(.2126f*c[0]+.7152f*c[1]+.0722f*c[2])); }
    for(int l=0;l<17;l++)for(int v=0;v<128;v++)for(int u=0;u<128;u++){ float Y=l/16.f,U=(2*u-127.5f)/255,V=(2*v-127.5f)/255; float c[3]={Y+1.402f*V,Y-.344136f*U-.714136f*V,Y+1.772f*U}; through(t,c); float o=.2126f*c[0]+.7152f*c[1]+.0722f*c[2]; float uo=(c[2]-o)/1.8556f*224+128,vo=(c[0]-o)/1.5748f*224+128; float du=uo-(2*u+.5f),dv=vo-(2*v+.5f); auto s=[](float d){ return (signed char)(d<-127?-127:d>127?127:d<0?d-.5f:d+.5f); }; n->c[l][v*128+u][0]=s(du); n->c[l][v*128+u][1]=s(dv); }
    n->stamp=stamp; n->there=true;
    pthread_rwlock_wrlock(&readers);
    T=n;
    pthread_rwlock_unlock(&readers); LOG("camera look read"); }
  free(t); pthread_mutex_unlock(&tl); return ok; }
static bool planes(AImage* image,Yuv& s){
  int ny,nu,nv,ys,cs,cs2,step,step2,yStep;
  int32_t w,h;
  u8 *y,*u,*v;
  if(AImage_getWidth(image,&w) || AImage_getHeight(image,&h) ||
      AImage_getPlaneData(image,0,&y,&ny) || AImage_getPlaneData(image,1,&u,&nu) ||
      AImage_getPlaneData(image,2,&v,&nv) ||
      AImage_getPlaneRowStride(image,0,&ys) || AImage_getPlaneRowStride(image,1,&cs) ||
      AImage_getPlaneRowStride(image,2,&cs2) ||
      AImage_getPlanePixelStride(image,0,&yStep) || AImage_getPlanePixelStride(image,1,&step) ||
      AImage_getPlanePixelStride(image,2,&step2))return false;
  if(yStep!=1 || step!=step2 || cs!=cs2)return false;
  s={y,u,v,ys,cs,step,w,h};
  return camera_planes(s,ny,nu,nv);
}

// The preview and photo callbacks can overlap a change of look. Let
// readers finish with the old table before its storage can be reused.
static void convert(const Yuv& s,u8* out,int st,bool parallel) {
  pthread_rwlock_rdlock(&readers);
  u8* chroma=out+(size_t)st*s.h;
  if(parallel)lay_all(*T,s,out,chroma,st);
  else lay(*T,s,out,chroma,st,0,s.h);
  pthread_rwlock_unlock(&readers);
}
// ---- the cameras ----
static ACameraManager*mgr(){ static ACameraManager*m=ACameraManager_create(); return m; }
static bool get(ACameraMetadata*m,u32 tag,ACameraMetadata_const_entry&e){ return ACameraMetadata_getConstEntry(m,tag,&e)==ACAMERA_OK&&e.count>0; }
// Android tells apps of one camera on the back. Some phones have another one with the same lenses and more of them, for the maker's own camera app: on the Xiaomi 14 Ultra camera 0 is the ultra wide and the main lens, camera 6 these and both teles. If it can be opened, it is taken instead; HarmonyOS only knows the number of the first one
static int wider[2]={-2,-1}; // {the camera Android names (-2: not looked yet), the one that is opened for it (-1: itself)}
static int lenses(ACameraMetadata*m,int*o,int max){ ACameraMetadata_const_entry e; int n=0; if(get(m,ACAMERA_LOGICAL_MULTI_CAMERA_PHYSICAL_IDS,e))for(u32 i=0;i<e.count&&n<max;){ o[n++]=atoi((const char*)e.data.u8+i); while(i<e.count&&e.data.u8[i])i++; i++; } return n; }
static void widen(int id,ACameraMetadata*m){ if(wider[0]==id)return; wider[0]=id; wider[1]=-1; int a[16],b[16],n=lenses(m,a,16),best=n; if(n<2)return; ACameraMetadata_const_entry e; float z=get(m,ACAMERA_CONTROL_ZOOM_RATIO_RANGE,e)?e.data.f[0]:1;
  for(int k=0;k<32;k++){ if(k==id)continue; char t[8]; snprintf(t,sizeof t,"%d",k); ACameraMetadata*x=nullptr; if(ACameraManager_getCameraCharacteristics(mgr(),t,&x)||!x)continue; int c=lenses(x,b,16),same=0; for(int i=0;i<n;i++)for(int j=0;j<c;j++)same+=a[i]==b[j]; bool ok=c>best&&same==n&&get(x,ACAMERA_LENS_FACING,e)&&e.data.u8[0]==ACAMERA_LENS_FACING_BACK&&get(x,ACAMERA_CONTROL_ZOOM_RATIO_RANGE,e)&&e.data.f[0]<=z; ACameraMetadata_free(x); if(ok){ best=c; wider[1]=k; } }
  if(wider[1]>=0)LOG("camera %d has %d lenses, camera %d the same and more: %d",id,n,wider[1],best); }
struct Lens { int id; float z; }; static Lens glass[16]; static int nglass=0; // the lenses of the back camera and from which zoom on each of them shows enough
static float reach(ACameraMetadata*m){ ACameraMetadata_const_entry e; float f=get(m,ACAMERA_LENS_INFO_AVAILABLE_FOCAL_LENGTHS,e)?e.data.f[0]:0,w=get(m,ACAMERA_SENSOR_INFO_PHYSICAL_SIZE,e)?e.data.f[0]:0; return w>0?f/w:0; }
static void measure(ACameraMetadata*m){ if(nglass)return; int id[16],n=lenses(m,id,16); float one=reach(m); if(one<=0)return; for(int i=0;i<n;i++){ char t[8]; snprintf(t,sizeof t,"%d",id[i]); ACameraMetadata*x=nullptr; if(ACameraManager_getCameraCharacteristics(mgr(),t,&x)||!x)continue; glass[nglass]={id[i],reach(x)/one}; LOG("lens %d: from zoom %.2f on",id[i],glass[nglass].z); nglass++; ACameraMetadata_free(x); } }
static int real(int id){ return id==wider[0]&&wider[1]>=0?wider[1]:id; }
static int list(CamInfo*o,int max){ if(!table())return 0; ACameraIdList*l=nullptr; if(ACameraManager_getCameraIdList(mgr(),&l)||!l)return 0; int n=0; bool have[2]={}; for(int i=0;i<l->numCameras&&n<max;i++){ ACameraMetadata*m=nullptr; if(ACameraManager_getCameraCharacteristics(mgr(),l->cameraIds[i],&m)||!m)continue; ACameraMetadata_const_entry e; CamInfo c; memset(&c,0,sizeof c); c.id=atoi(l->cameraIds[i]); int f=get(m,ACAMERA_LENS_FACING,e)?e.data.u8[0]:2; if(f>1||have[f]){ ACameraMetadata_free(m); continue; } c.front=f==ACAMERA_LENS_FACING_FRONT; if(!c.front){ widen(c.id,m); if(real(c.id)!=c.id){ char t[8]; snprintf(t,sizeof t,"%d",real(c.id)); ACameraMetadata*x=nullptr; if(!ACameraManager_getCameraCharacteristics(mgr(),t,&x)&&x){ ACameraMetadata_free(m); m=x; } } measure(m); } c.turn=get(m,ACAMERA_SENSOR_ORIENTATION,e)?e.data.i32[0]:90; if(!folds&&lies>=0){ if(lay0<0)lay0=lies; c.turn=(c.turn+(c.front?lay0:360-lay0)+(!tablet?0:c.front?270:90))%360; } c.flash=get(m,ACAMERA_FLASH_INFO_AVAILABLE,e)?e.data.u8[0]:0; if(get(m,ACAMERA_CONTROL_AE_COMPENSATION_RANGE,e)){ c.evmin=e.data.i32[0]; c.evmax=e.data.i32[1]; } c.evstep=get(m,ACAMERA_CONTROL_AE_COMPENSATION_STEP,e)&&e.data.r[0].denominator?(float)e.data.r[0].numerator/(float)e.data.r[0].denominator:.1f;
    c.zmin=c.zmax=1; if(get(m,ACAMERA_CONTROL_ZOOM_RATIO_RANGE,e)){ c.zmin=e.data.f[0]; c.zmax=e.data.f[1]; } c.focal=get(m,ACAMERA_LENS_INFO_AVAILABLE_FOCAL_LENGTHS,e)?e.data.f[0]:5; if(get(m,ACAMERA_SENSOR_INFO_ACTIVE_ARRAY_SIZE,e)){ c.w=e.data.i32[2]; c.h=e.data.i32[3]; }
    if(get(m,ACAMERA_SCALER_AVAILABLE_STREAM_CONFIGURATIONS,e))for(u32 k=0;k+3<e.count;k+=4){ const int32_t*p=e.data.i32+k; if(p[0]!=AIMAGE_FORMAT_YUV_420_888||p[3])continue; int w=p[1],h=p[2]; if(w<h||(w&3)||(h&1))continue; bool shape=w*3==h*4||w*9==h*16||w==h; if(shape&&((w<=1920&&h<=1440)||(w==3840&&h==2160))&&w>=640&&c.nsize<24){ c.size[c.nsize][0]=w; c.size[c.nsize++][1]=h; } bool wide=w*3==h*4||(w*9<=h*16+72&&w*9>=h*16-72)||w==h; if(wide&&w*(i64_)h<=4096*3072&&w*(i64_)h>=1900000&&c.nshot<12){ c.shot[c.nshot][0]=w; c.shot[c.nshot++][1]=h; } }
    have[f]=true; ACameraMetadata_free(m); o[n++]=c; LOG("camera %d: %s, zoom %.1f to %.1f, %d sizes, %d for photos",c.id,c.front?"front":"back",c.zmin,c.zmax,c.nsize,c.nshot); } ACameraManager_deleteCameraIdList(l);
    if(folds)for(int i=0,k=n;i<k;i++){ o[i].folds=2; if(n<max){ o[n]=o[i]; o[n].folds=1; if(lies!=-1&&lies!=-3)o[n].turn=(o[n].turn+(o[n].front?90:270))%360; n++; } } // HarmonyOS shows its apps only the cameras for the state the phone is in: Android's ones are there for both
    return n; }
struct Cam { int s; int id=-1; CShm*m=nullptr; size_t len=0; ACameraDevice*d=nullptr; ACameraCaptureSession*q=nullptr; ACaptureSessionOutputContainer*box=nullptr; ACaptureSessionOutput*out[2]={}; ACameraOutputTarget*to[2]={}; AImageReader*r[2]={}; ANativeWindow*win[2]={}; ACaptureRequest*run=nullptr;
  int aw=0,ah=0,frames=0,turn=0,quality=95,raw=0; float zmin=1,zmax=1; u32 shot=0; bool shooting=false; float zoom=1; int flash=0,ev=0,focus=1,fps[2]={0,0}; bool point=false; float px=0,py=0; long asked=0,shown=0;
  bool plain=false; int want=1,have=0,lost=0,sw=0,sh=0,sst=0; u8*pile[merge::MOST]={}; // the pictures one photo is made of
  int lens=-1,narrow=0,tries=0; bool round=false,closing=false; pthread_mutex_t rl=PTHREAD_MUTEX_INITIALIZER; // which lens is in use, and the way round to another one
  pthread_mutex_t l=PTHREAD_MUTEX_INITIALIZER; float eq=0; bool told=false; };
static void wake(CShm*m){ __atomic_add_fetch(&m->tick,1,__ATOMIC_RELEASE); syscall(SYS_futex,&m->tick,FUTEX_WAKE,8,nullptr,nullptr,0); }
static void gone(void*p,ACameraDevice*){ Cam*c=(Cam*)p; LOG("camera taken away"); if(c->m){ __atomic_store_n(&c->m->dead,1,__ATOMIC_RELEASE); wake(c->m); } }
static void broken(void*p,ACameraDevice*,int e){ LOG("camera error %d",e); gone(p,nullptr); }
static void none(void*,ACameraCaptureSession*){}
static void frame(void*p,AImageReader*r){ Cam*c=(Cam*)p; AImage*i=nullptr; if(AImageReader_acquireLatestImage(r,&i)||!i)return; CShm*m=c->m; Yuv s; if(!(++c->frames%30))table(); int k=-1; u32 now=m->newest; for(int j=0;j<C_FRAMES;j++)if((u32)j!=now&&!__atomic_load_n(&m->f[j].busy,__ATOMIC_SEQ_CST)){ k=j; break; }
  if(k>=0&&planes(i,s)&&s.w==(int)m->w&&s.h==(int)m->h){ __atomic_add_fetch(&m->f[k].seq,1,__ATOMIC_SEQ_CST); if(__atomic_load_n(&m->f[k].busy,__ATOMIC_SEQ_CST)){ __atomic_add_fetch(&m->f[k].seq,1,__ATOMIC_SEQ_CST); } else { u8*o=(u8*)m+C_HEAD+(size_t)m->frame*k; i64_ t0=ns(); convert(s,o,(int)m->stride,false); if(over())half(o,s.w,s.h,(int)m->stride); m->f[k].time=t0; __atomic_add_fetch(&m->f[k].seq,1,__ATOMIC_SEQ_CST); __atomic_store_n(&m->newest,(u32)k,__ATOMIC_RELEASE); wake(m); if(c->frames==1||c->frames%600==0)LOG("camera picture %d: %dx%d, look took %.1f ms",c->frames,s.w,s.h,(double)(ns()-t0)/1e6); } }
  AImage_delete(i); }
// ---- photos ----
// How a photo was taken comes on a way of its own, before the picture or after it. The angle of view is that of the camera's main lens at zoom 1, whichever lens is in use
static float film(const char*id){ ACameraMetadata*m=nullptr; float r=0; if(!ACameraManager_getCameraCharacteristics(mgr(),id,&m)&&m){ ACameraMetadata_const_entry e; float f=get(m,ACAMERA_LENS_INFO_AVAILABLE_FOCAL_LENGTHS,e)?e.data.f[0]:0; if(f>0&&get(m,ACAMERA_SENSOR_INFO_PHYSICAL_SIZE,e)&&e.count>1&&e.data.f[0]>0)r=f*43.2666f/__builtin_sqrtf(e.data.f[0]*e.data.f[0]+e.data.f[1]*e.data.f[1]); ACameraMetadata_free(m); } return r; }
static void taken(void*p,ACameraCaptureSession*,ACaptureRequest*,const ACameraMetadata*m){ Cam*c=(Cam*)p; ACameraMetadata_const_entry e; auto has=[&](u32 tag){ return !ACameraMetadata_getConstEntry(m,tag,&e)&&e.count>0; }; Taken t={};
  if(has(ACAMERA_SENSOR_EXPOSURE_TIME))t.ns=e.data.i64[0]; if(has(ACAMERA_SENSOR_SENSITIVITY))t.iso=e.data.i32[0]; if(has(ACAMERA_CONTROL_POST_RAW_SENSITIVITY_BOOST)&&e.data.i32[0]>0)t.iso=(int)((i64_)t.iso*e.data.i32[0]/100); if(has(ACAMERA_LENS_APERTURE))t.f=e.data.f[0]; if(has(ACAMERA_LENS_FOCAL_LENGTH))t.mm=e.data.f[0]; float z=has(ACAMERA_CONTROL_ZOOM_RATIO)?e.data.f[0]:1; t.mm35=(int)(c->eq*z+.5f); t.when=time(nullptr);
  pthread_mutex_lock(&c->l); if(c->shooting&&!c->told){ c->m->taken=t; __atomic_store_n(&c->told,true,__ATOMIC_RELEASE); LOG("photo: %.2f ms, ISO %d, f/%.1f, %.2f mm, as %d mm",(double)t.ns/1e6,t.iso,(double)t.f,(double)t.mm,t.mm35); } pthread_mutex_unlock(&c->l); }
static void await(Cam*c){ for(int i=0;i<60&&!__atomic_load_n(&c->told,__ATOMIC_ACQUIRE);i++)usleep(5000); }
struct Out { u8*p; size_t n,cap; };
static bool write_out(void*u,const void*d,size_t n){ Out*o=(Out*)u; if(o->n+n>o->cap)return false; memcpy(o->p+o->n,d,n); o->n+=n; return true; }
static void unpile(Cam&c){ for(auto&p:c.pile){ free(p); p=nullptr; } c.have=c.lost=0; }
static void unfit(Cam&c,u32 id){ c.m->jpeg_err=1; c.m->jpeg_len=0; __atomic_store_n(&c.m->jpeg_id,id,__ATOMIC_RELEASE); wake(c.m); pthread_mutex_lock(&c.l); c.shooting=false; pthread_mutex_unlock(&c.l); }
// how clearly a picture is drawn: a hand that shook blurs some of them more than others
static long clear(const u8*y,int w,int h,int st){ long t=0; for(int j=h/8;j<h*7/8;j+=8){ const u8*p=y+(size_t)st*j; for(int x=w/8;x<w*7/8;x+=2){ int d=p[x]-p[x+4]; d=d<0?-d:d; if(d>12)t+=d*d; } } return t; }
// all pictures of a photo are there: they become one, and that becomes what HarmonyOS asked for
static void develop(Cam*c){ CShm*m=c->m; i64_ t0=ns(); u32 id=c->shot; int err=1,n=c->have,st=c->sst; u32 len=0; struct{ int w,h; } s={c->sw,c->sh}; u8*nv=nullptr,*rgb=nullptr; size_t all=(size_t)st*s.h*3/2;
  if(n>1&&!(s.h&1)&&(nv=(u8*)malloc(all))){ int best=0; long top=-1; for(int i=0;i<n&&i<4;i++)if(long k=clear(c->pile[i],s.w,s.h,st);k>top){ top=k; best=i; } merge::Pic p[merge::MOST]; for(int i=0;i<n;i++){ u8*q=c->pile[i==0?best:i==best?0:i]; p[i]={q,q+(size_t)st*s.h}; } if(!merge::photo(p,n,st,s.h,nv,nv+(size_t)st*s.h,c->plain?1.2f:.4f)){ free(nv); nv=nullptr; } }
  if(!nv&&n){ nv=c->pile[0]; c->pile[0]=nullptr; } unpile(*c); i64_ t1=ns(); if(nv&&over())half(nv,s.w,s.h,st);
  if(nv&&c->raw){ len=(u32)all; if(len<=m->cap&&!(s.h&1)){ memcpy((u8*)m+C_HEAD+(size_t)m->frame*C_FRAMES,nv,len); m->pw=(u32)s.w; m->ph=(u32)s.h; m->pstride=(u32)st; err=0; } else len=0; }
  else if(nv){ rgb=(u8*)malloc((size_t)s.w*s.h*4); if(rgb){ camera_rgb(nv,rgb,st,s.w,s.h);
      // the picture's start, then which way is up and how it was taken (EXIF), then what the compressor made
      u8*o=(u8*)m+C_HEAD+(size_t)m->frame*C_FRAMES; await(c); const size_t part=(size_t)exif(o+6,c->turn,m->taken),head=part+6; o[0]=0xff; o[1]=0xd8; o[2]=0xff; o[3]=0xe1; o[4]=(u8)((part+2)>>8); o[5]=(u8)(part+2); Out u={o+head-2,0,m->cap-head}; u8 save[2]={o[head-2],o[head-1]}; AndroidBitmapInfo b={(u32)s.w,(u32)s.h,(u32)s.w*4,ANDROID_BITMAP_FORMAT_RGBA_8888,ANDROID_BITMAP_FLAGS_ALPHA_OPAQUE};
      int e=AndroidBitmap_compress(&b,ADATASPACE_SRGB,rgb,ANDROID_BITMAP_COMPRESS_FORMAT_JPEG,c->quality,&u,write_out); if(!e&&u.n>2){ o[head-2]=save[0]; o[head-1]=save[1]; len=(u32)(head-2+u.n); err=0; } else LOG("photo: compressing gives %d",e); } }
  free(nv); free(rgb); await(c); m->jpeg_len=len; m->jpeg_err=(u32)err; __atomic_store_n(&m->jpeg_id,id,__ATOMIC_RELEASE); wake(m); LOG("photo %u: %dx%d from %d pictures, %u bytes; %.0f ms to make one of them, %.0f ms in all",id,s.w,s.h,n,len,(double)(t1-t0)/1e6,(double)(ns()-t0)/1e6); pthread_mutex_lock(&c->l); c->shooting=false; pthread_mutex_unlock(&c->l); }
static void photo(void*p,AImageReader*r){ Cam*c=(Cam*)p; AImage*i=nullptr; if(AImageReader_acquireNextImage(r,&i)||!i)return; CShm*m=c->m; if(!c->have){ m->jpeg_time=ns(); __atomic_store_n(&m->jpeg_shutter,c->shot,__ATOMIC_RELEASE); wake(m); }
  Yuv s; u8*nv=nullptr; int st=0; if(c->have<c->want&&planes(i,s)){ st=(s.w+63)&~63; if((nv=(u8*)calloc(1,(size_t)st*s.h*3/2)))convert(s,nv,st,true); } AImage_delete(i);
  pthread_mutex_lock(&c->l); bool on=c->shooting&&c->have+c->lost<c->want; if(on&&nv){ c->sw=s.w; c->sh=s.h; c->sst=st; c->pile[c->have++]=nv; nv=nullptr; } else if(on)c->lost++; bool all=on&&c->have+c->lost>=c->want; pthread_mutex_unlock(&c->l); free(nv); if(all){ if(c->have)develop(c); else unfit(*c,c->shot); } }
static void fill(Cam&c,ACaptureRequest*q,bool still){ float zoom=c.round&&!still?.9f:c.zoom; ACaptureRequest_setEntry_float(q,ACAMERA_CONTROL_ZOOM_RATIO,1,&zoom); u8 ae=c.flash==1?ACAMERA_CONTROL_AE_MODE_ON_ALWAYS_FLASH:c.flash==2?ACAMERA_CONTROL_AE_MODE_ON_AUTO_FLASH:ACAMERA_CONTROL_AE_MODE_ON,fl=c.flash==3?ACAMERA_FLASH_MODE_TORCH:ACAMERA_FLASH_MODE_OFF,af=c.focus==1&&!c.point?ACAMERA_CONTROL_AF_MODE_CONTINUOUS_PICTURE:ACAMERA_CONTROL_AF_MODE_AUTO; ACaptureRequest_setEntry_u8(q,ACAMERA_CONTROL_AE_MODE,1,&ae); ACaptureRequest_setEntry_u8(q,ACAMERA_FLASH_MODE,1,&fl); ACaptureRequest_setEntry_u8(q,ACAMERA_CONTROL_AF_MODE,1,&af); int32_t ev=c.ev; ACaptureRequest_setEntry_i32(q,ACAMERA_CONTROL_AE_EXPOSURE_COMPENSATION,1,&ev); if(c.fps[1]&&!still){ int32_t f[2]={c.fps[0],c.fps[1]}; ACaptureRequest_setEntry_i32(q,ACAMERA_CONTROL_AE_TARGET_FPS_RANGE,2,f); }
  if(c.point){ int s=c.aw/10,x=(int)(c.px*(float)c.aw)-s/2,y=(int)(c.py*(float)c.ah)-s/2; if(x<0)x=0; if(y<0)y=0; if(x>c.aw-s-1)x=c.aw-s-1; if(y>c.ah-s-1)y=c.ah-s-1; int32_t a[5]={x,y,x+s,y+s,1000}; ACaptureRequest_setEntry_i32(q,ACAMERA_CONTROL_AF_REGIONS,5,a); ACaptureRequest_setEntry_i32(q,ACAMERA_CONTROL_AE_REGIONS,5,a); } }
static void seen(void*p,ACameraCaptureSession*,ACaptureRequest*,const ACameraMetadata*m);
static void again(Cam&c,bool focus){ struct Hold{ pthread_mutex_t&l; Hold(pthread_mutex_t&l):l(l){ pthread_mutex_lock(&l); } ~Hold(){ pthread_mutex_unlock(&l); } } hold(c.rl); if(!c.q||!c.run||c.closing)return; if(focus&&c.point){ fill(c,c.run,false); u8 t=ACAMERA_CONTROL_AF_TRIGGER_START; ACaptureRequest_setEntry_u8(c.run,ACAMERA_CONTROL_AF_TRIGGER,1,&t); int k; ACameraCaptureSession_capture(c.q,nullptr,1,&c.run,&k); t=ACAMERA_CONTROL_AF_TRIGGER_IDLE; ACaptureRequest_setEntry_u8(c.run,ACAMERA_CONTROL_AF_TRIGGER,1,&t); } fill(c,c.run,false); int k; ACameraCaptureSession_captureCallbacks cb; memset(&cb,0,sizeof cb); cb.context=&c; cb.onCaptureCompleted=seen; cb.onCaptureStarted=[](void*p,ACameraCaptureSession*,const ACaptureRequest*q,int64_t){ void*u=nullptr; if(!ACaptureRequest_getUserContext(q,&u)&&u)__atomic_store_n(&((Cam*)p)->shown,(long)u,__ATOMIC_RELEASE); }; ACaptureRequest_setUserContext(c.run,(void*)++c.asked); if(int e=ACameraCaptureSession_setRepeatingRequest(c.q,&cb,1,&c.run,&k)){ LOG("camera settings: %d",e); c.asked=__atomic_load_n(&c.shown,__ATOMIC_ACQUIRE); } }
// The phone chooses the lens. On the Xiaomi 14 Ultra it stayed with the tele at zoom 1 when something was very near: a third of what should be seen. Then zoom .9 is asked for until the lens has changed, which leads to the ultra wide
static void seen(void*p,ACameraCaptureSession*,ACaptureRequest*,const ACameraMetadata*m){ Cam*c=(Cam*)p; ACameraMetadata_const_entry e; if(ACameraMetadata_getConstEntry(m,ACAMERA_LOGICAL_MULTI_CAMERA_ACTIVE_PHYSICAL_ID,&e)||!e.count)return; int l=atoi((const char*)e.data.u8); float z=ACameraMetadata_getConstEntry(m,ACAMERA_CONTROL_ZOOM_RATIO,&e)?0:e.data.f[0],own=0; for(int i=0;i<nglass;i++)if(glass[i].id==l)own=glass[i].z; bool go=false; pthread_mutex_lock(&c->rl);
  if(l!=c->lens){ LOG("lens %d at zoom %.2f",l,z); c->lens=l; c->narrow=0; go=c->round; c->round=false; } else if(c->round){ if(++c->narrow>45){ c->narrow=0; c->round=false; go=true; } } else { bool bad=own>c->zoom*1.1f&&z<c->zoom*1.02f; c->narrow=bad?c->narrow+1:0; if(c->narrow>=8&&c->tries<2&&c->zmin<.89f){ c->narrow=0; c->tries++; c->round=go=true; LOG("lens %d shows too little for zoom %.2f",l,c->zoom); } }
  pthread_mutex_unlock(&c->rl); if(go)again(*c,false); }
static void shoot(Cam&c,u32 id,int turn,int quality,int raw){ pthread_mutex_lock(&c.l); for(int i=0;c.shooting&&i<60;i++){ pthread_mutex_unlock(&c.l); usleep(50000); pthread_mutex_lock(&c.l); } c.shooting=true; c.told=false; c.m->taken={}; c.shot=id; c.raw=raw; c.turn=turn; c.quality=quality<1||quality>100?95:quality; pthread_mutex_unlock(&c.l); int e=c.r[1]?0:-1;
  // several pictures without the noise reduction of the phone's camera, which paints over what is fine in a single picture; with the flash only one
  static const int most=(double)sysconf(_SC_PHYS_PAGES)*(double)sysconf(_SC_PAGESIZE)>7e9?merge::MOST:merge::MOST/2; pthread_mutex_lock(&c.l); unpile(c); c.want=c.flash==1||c.flash==2?1:most; pthread_mutex_unlock(&c.l);
  ACaptureRequest*q[merge::MOST]={}; int n=0; for(;!e&&n<c.want;n++){ if((e=ACameraDevice_createCaptureRequest(c.d,TEMPLATE_STILL_CAPTURE,&q[n])))break; ACaptureRequest_addTarget(q[n],c.to[1]); fill(c,q[n],true); if(c.want>1&&c.plain){ u8 off=ACAMERA_NOISE_REDUCTION_MODE_OFF; ACaptureRequest_setEntry_u8(q[n],ACAMERA_NOISE_REDUCTION_MODE,1,&off); off=ACAMERA_EDGE_MODE_OFF; ACaptureRequest_setEntry_u8(q[n],ACAMERA_EDGE_MODE,1,&off); } }
  if(!e){ int k; static ACameraCaptureSession_captureCallbacks cb; cb.context=&c; cb.onCaptureCompleted=taken; cb.onCaptureFailed=[](void*p,ACameraCaptureSession*,ACaptureRequest*,ACameraCaptureFailure*){ Cam*c=(Cam*)p; LOG("photo: a picture failed"); pthread_mutex_lock(&c->l); bool on=c->shooting&&c->have+c->lost<c->want; if(on)c->lost++; bool all=on&&c->have+c->lost>=c->want; pthread_mutex_unlock(&c->l); if(all){ if(c->have)develop(c); else unfit(*c,c->shot); } }; e=ACameraCaptureSession_capture(c.q,&cb,n,q,&k); }
  for(auto*x:q)if(x)ACaptureRequest_free(x); if(e){ LOG("photo: %d",e); unfit(c,id); } }
// Some settings (the number of pictures per second) make the maker's camera program arrange everything anew. Closed in the middle of that it crashed on the Xiaomi 14 Ultra, and HarmonyOS changes them just before it leaves a mode: so the first picture with the newest settings is waited for
static void settle(Cam&c){ int i=0; for(;c.q&&i<150&&__atomic_load_n(&c.shown,__ATOMIC_ACQUIRE)<c.asked&&!__atomic_load_n(&c.m->dead,__ATOMIC_ACQUIRE);i++)usleep(10000); if(i)LOG("camera: the settings took effect after %d ms, now it can close",i*10); }
static void shut(Cam&c){ for(int i=0;i<300;i++){ pthread_mutex_lock(&c.l); bool on=c.shooting&&c.have; pthread_mutex_unlock(&c.l); if(!on)break; usleep(10000); } if(c.m)settle(c); pthread_mutex_lock(&c.rl); c.closing=true; pthread_mutex_unlock(&c.rl); if(c.q){ ACameraCaptureSession_stopRepeating(c.q); ACameraCaptureSession_close(c.q); } if(c.d)ACameraDevice_close(c.d); if(c.run)ACaptureRequest_free(c.run); for(int i=0;i<2;i++){ if(c.to[i])ACameraOutputTarget_free(c.to[i]); if(c.out[i])ACaptureSessionOutput_free(c.out[i]); if(c.r[i]){ AImageReader_setImageListener(c.r[i],nullptr); AImageReader_delete(c.r[i]); } if(c.win[i])ANativeWindow_release(c.win[i]); } if(c.box)ACaptureSessionOutputContainer_free(c.box); unpile(c); if(c.m)munmap(c.m,c.len); c.m=nullptr; }
static int open(Cam&c,const CMsg&q,int&fd){ CamInfo in[4]; int k=-1; for(int t=0;t<25&&k<0;t++){ if(t)usleep(200000); int n=list(in,4); for(int i=0;i<n;i++)if(in[i].id==(int)q.cam)k=i; if(k<0&&!table())break; } if(k<0)return -19; // away for some seconds after the maker's camera program has crashed and starts anew
  CamInfo&I=in[k]; c.aw=I.w; c.ah=I.h; c.zmin=I.zmin; c.zmax=I.zmax; int pw=0,ph=0; if(q.what>0&&q.turn>0){ float best=1e9f; for(int i=0;i<I.nshot;i++){ float r=(float)I.shot[i][0]*(float)q.turn/((float)I.shot[i][1]*(float)q.what); r=r<1?1/r:r; float a=(float)I.shot[i][0]*(float)I.shot[i][1]/((float)q.what*(float)q.turn); float bad=(r-1)*20+(a<1?1/a-1:(a-1)*.2f); if(bad<best){ best=bad; pw=I.shot[i][0]; ph=I.shot[i][1]; } } } c.zoom=q.f[0]<I.zmin?I.zmin:q.f[0]>I.zmax?I.zmax:q.f[0]; int w=0,h=0; for(int i=0;i<I.nsize;i++){ int*z=I.size[i]; if(z[0]>=q.w&&z[1]>=q.h&&(!w||z[0]*z[1]<w*h)){ w=z[0]; h=z[1]; } }
  // nothing near: a little smaller is better than several times as many points as anybody sees (2400x1352 from 3840x2160 left 13 pictures per second)
  if((long)w*h>2L*q.w*q.h){ int a=0,b=0; for(int i=0;i<I.nsize;i++){ int*z=I.size[i]; if(z[0]<=q.w&&z[1]<=q.h&&4*z[0]>=3*(int)q.w&&4*z[1]>=3*(int)q.h&&z[0]*z[1]>a*b){ a=z[0]; b=z[1]; } } if(a){ w=a; h=b; } }
  if(!w)for(int i=0;i<I.nsize;i++)if(I.size[i][0]*I.size[i][1]>w*h){ w=I.size[i][0]; h=I.size[i][1]; } if(!w)return -22; 
  int st=(w+63)&~63; u32 fr=(u32)((st*h*3/2+4095)&~4095); c.len=C_HEAD+(size_t)fr*C_FRAMES+C_JPEG; fd=(int)syscall(SYS_memfd_create,"msh camera",1); if(fd<0||ftruncate(fd,(long)c.len))return -12; void*p=mmap(nullptr,c.len,PROT_READ|PROT_WRITE,MAP_SHARED,fd,0); if(p==MAP_FAILED)return -12; c.m=(CShm*)p; c.m->w=(u32)w; c.m->h=(u32)h; c.m->stride=(u32)st; c.m->frame=fr; c.m->cap=C_JPEG; c.m->newest=~0u;
  char id[16]; snprintf(id,sizeof id,"%d",real((int)q.cam)); c.eq=film(id); static ACameraDevice_StateCallbacks cb; cb.context=&c; cb.onDisconnected=gone; cb.onError=broken; ACameraDevice_StateCallbacks mine=cb; int e=0; auto start=[&]{ for(int t=0;t<8;t++){ if(t)usleep(250000); e=ACameraManager_openCamera(mgr(),id,&mine,&c.d); if(!e||e==ACAMERA_ERROR_PERMISSION_DENIED)break; } }; start(); if(e&&real((int)q.cam)!=(int)q.cam){ LOG("camera %s does not open (%d), camera %u is taken",id,e,q.cam); snprintf(id,sizeof id,"%u",q.cam); start(); } if(e){ LOG("camera %s does not open: %d",id,e); return e; }
  { ACameraMetadata*m=nullptr; ACameraMetadata_const_entry e; char id[12]; snprintf(id,sizeof id,"%d",(int)q.cam); if(!ACameraManager_getCameraCharacteristics(mgr(),id,&m)&&m){ if(get(m,ACAMERA_NOISE_REDUCTION_AVAILABLE_NOISE_REDUCTION_MODES,e))for(u32 i=0;i<e.count;i++)c.plain|=e.data.u8[i]==ACAMERA_NOISE_REDUCTION_MODE_OFF; ACameraMetadata_free(m); } }
  int size[2][2]={{w,h},{pw,ph}}; ACaptureSessionOutputContainer_create(&c.box); for(int i=0;i<(pw?2:1);i++){ if((e=AImageReader_new(size[i][0],size[i][1],AIMAGE_FORMAT_YUV_420_888,i?2:4,&c.r[i])))return e; AImageReader_ImageListener li={&c,i?photo:frame}; AImageReader_setImageListener(c.r[i],&li); AImageReader_getWindow(c.r[i],&c.win[i]); ANativeWindow_acquire(c.win[i]); ACaptureSessionOutput_create(c.win[i],&c.out[i]); ACaptureSessionOutputContainer_add(c.box,c.out[i]); ACameraOutputTarget_create(c.win[i],&c.to[i]); }
  static ACameraCaptureSession_stateCallbacks sc={nullptr,none,none,none}; if((e=ACameraDevice_createCaptureSession(c.d,c.box,&sc,&c.q)))return e; if((e=ACameraDevice_createCaptureRequest(c.d,TEMPLATE_PREVIEW,&c.run)))return e; ACaptureRequest_addTarget(c.run,c.to[0]); again(c,false); LOG("camera %s open: %dx%d, photos %dx%d, zoom %.2f",id,w,h,pw,ph,c.zoom); return 0; }
// HarmonyOS changes the mode by closing one connection and opening the next at once. Android's camera has to be closed before it is opened again: opened too early, it throws the first one out, and on the Xiaomi 14 Ultra the maker's camera program crashed over that
static pthread_mutex_t turn_l=PTHREAD_MUTEX_INITIALIZER; static pthread_cond_t turn_c=PTHREAD_COND_INITIALIZER; static Cam*holder=nullptr;
static void take(Cam*c){ timespec t; clock_gettime(CLOCK_REALTIME,&t); t.tv_sec+=3; pthread_mutex_lock(&turn_l); while(holder&&holder!=c)if(pthread_cond_timedwait(&turn_c,&turn_l,&t)){ LOG("the camera before is still open"); break; } holder=c; pthread_mutex_unlock(&turn_l); }
static void leave(Cam*c){ pthread_mutex_lock(&turn_l); if(holder==c){ holder=nullptr; pthread_cond_broadcast(&turn_c); } pthread_mutex_unlock(&turn_l); }
extern "C" __attribute__((visibility("default"))) jboolean Java_moe_n4tsu_ash_Main_filming(JNIEnv*,jclass){ pthread_mutex_lock(&turn_l); bool is=holder; pthread_mutex_unlock(&turn_l); return is; }
// one connection of HarmonyOS' camera host; returns when it closes
extern "C" __attribute__((visibility("default"))) void cam_serve(int s,bool two){ folds=two; Cam*c=new(malloc(sizeof(Cam))) Cam; c->s=s; for(;;){ CMsg q; ssize_t r=recv(s,&q,sizeof q,0); if(r!=(ssize_t)sizeof q)break;
    if(q.op==C_LIST){ CamInfo o[4]; int n=list(o,4); send(s,o,n?sizeof(CamInfo)*(size_t)n:1,MSG_NOSIGNAL); }
    else if(q.op==C_OPEN&&!c->d){ int fd=-1; take(c); int e=open(*c,q,fd); CMsg a; memset(&a,0,sizeof a); a.op=C_OPEN; a.err=e; a.len=c->len; iovec v={&a,sizeof a}; alignas(8) char b[CMSG_SPACE(4)]; memset(b,0,sizeof b); msghdr h; memset(&h,0,sizeof h); h.msg_iov=&v; h.msg_iovlen=1; if(!e){ h.msg_control=b; h.msg_controllen=sizeof b; cmsghdr*k=CMSG_FIRSTHDR(&h); k->cmsg_level=SOL_SOCKET; k->cmsg_type=SCM_RIGHTS; k->cmsg_len=CMSG_LEN(4); memcpy(CMSG_DATA(k),&fd,4); } sendmsg(s,&h,MSG_NOSIGNAL); if(fd>=0)close(fd); if(e)break; }
    else if(q.op==C_SHOT&&c->q)shoot(*c,q.id,q.turn,q.quality,q.what);
    else if(q.op==C_SET&&c->q){ bool f=false; switch(q.what){ case CS_ZOOM: c->tries=0; c->zoom=q.f[0]<c->zmin?c->zmin:q.f[0]>c->zmax?c->zmax:q.f[0]; break; case CS_FLASH: c->flash=(int)q.f[0]; break; case CS_EV: c->ev=(int)q.f[0]; break; case CS_FOCUS: c->focus=(int)q.f[0]; if(c->focus==1)c->point=false; else f=true; break; case CS_POINT: c->px=q.f[0]; c->py=q.f[1]; c->point=c->px>0||c->py>0; f=true; break; case CS_FPS: c->fps[0]=(int)q.f[0]; c->fps[1]=(int)q.f[1]; break; } again(*c,f); }
    else if(q.op==C_TORCH){ int err=torch_set(q.what?(int)q.cam:-1,q.f[0]); CMsg a; memset(&a,0,sizeof a); a.op=C_TORCH; a.err=err; send(s,&a,sizeof a,MSG_NOSIGNAL); }
    else if(q.op==C_CLOSE)break; }
  bool was=c->d; shut(*c); leave(c); free(c); if(was)LOG("camera closed"); }
