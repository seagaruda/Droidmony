// Screen and texture buffers: replaces the vendor's libdisplay_buffer_vdi_impl. HarmonyOS' programs, Vulkan and Android's window use the same memory and nothing is copied.
// The class layout follows IDisplayBufferVdi of the firmware.
#include "link.h"
#include "ohos.h"
#include "gpu_backend.h"
enum { OK=0, FAIL=-1, BAD=-3, UNSUPPORTED=-5 };
struct AllocInfo { u32 w,h; u64 usage; u32 format,expected; };
struct Plane { u32 offset,hinc,vinc,pad; }; // as libsurface reads them: 16 bytes each, step to the next pixel, step to the next row
struct Layout { u32 format; Vec<Plane> planes; }; static_assert(sizeof(Layout)==32);
#include "meta.h"
// For an Adreno or a Mali the app makes a buffer as it is asked for, with room for the table of metadata behind the picture. Behind the bridge (vkbridge/) it is as Android's allocator likes it: the answer says how long the rows are,
// and the table is in a file beside the buffer (link.h).
static bool bridged(){ return msh_gpu::detect()==msh_gpu::Backend::Android; }
static int table_of(const BufferHandle&h){ return beside(h)?h.reserve[0]:h.fd; }
static u32 bpp(u32 f){ switch(f){ case 0:case 40:return 1; case 3:case 4:case 5:case 6:case 7:case 8:case 9:case 10:case 14:case 15:case 16:case 17:case 18:case 21:case 30:case 31:case 32:case 33:case 41:return 2; case 13:return 3; case 39:return 8; } return 4; }
// Format 38 is plain bytes, as long as "wide": pictures compressed for the GPU (ASTC: animated wallpapers, icons) come as one row of millions of them.
// On non-Mali Android Vulkan GPUs (e.g. Pixel 10 PowerVR) where YUV lacks DRM format modifiers, VK_IMAGE_TILING_LINEAR uses tight row pitch (width * bpp).
static bool tight_yuv(){ static int k=-1; if(k<0)k=msh_gpu::detect()==msh_gpu::Backend::Android&&access("/dev/mali0",F_OK)!=0; return k; }
static bool lent(); static u32 lent_row,lent_plane; // what the rows of pictures have to be multiples of there that Android has no format for, and where their second plane may begin
static bool layout(const AllocInfo&a,u32*stride,u64*size,u32*colours){ *colours=0; if(!a.w||!a.h||(a.format!=38&&(a.w>65536||a.h>65536)))return false; u32 h=(a.h+1)&~1u; bool ty=tight_yuv(); switch(a.format){
  case 24:case 25:case 28:case 29: *stride=ty?((a.w+1)&~1u):((a.w+255)&~255u); *size=(u64)*stride*h*3/2; break; case 35:case 36: *stride=ty?(((a.w+1)&~1u)*2):((a.w*2+255)&~255u); *size=(u64)*stride*h*3/2; break;
  case 22:case 23:case 26:case 27: *stride=ty?((a.w+1)&~1u):((a.w+255)&~255u); *size=(u64)*stride*h*2; break; case 38: *stride=a.w; *size=(u64)a.w*a.h; break;
  default:
    *stride=d_plain(a.usage)?d_tight(a.w*bpp(a.format),bpp(a.format)):d_row(a.w*bpp(a.format),bpp(a.format)); if(lent()&&!d_store(a.format))*stride=a.w*bpp(a.format);
    *size=(u64)*stride*a.h; } if(a.format!=38&&lent()&&!d_store(a.format)&&lent_row>1){ u32 s=(*stride+lent_row-1)&~(lent_row-1); *size=*size / *stride*s; *stride=s; }
  if((a.format==24||a.format==25||a.format==35||a.format==36)&&lent()&&lent_plane>1){ const u64 y=(u64)*stride*h,at=(y+lent_plane-1)&~(u64)(lent_plane-1); *size+=at-y; *colours=(u32)at; } if(a.expected>*size)*size=a.expected; return *size<(1ull<<31); }
// Behind the bridge the GPU may be one whose driver takes nothing but Android's buffers (HUAWEI's Maleoon, drivers/vkbridge/lent.h). The app then makes all of them and lends them to it, those that are never shown, too
static bool lent(){ static int k=-1; if(k>=0)return k; if(msh_gpu::detect()!=msh_gpu::Backend::Android)return k=0; DMsg m; memset(&m,0,D_HEAD); m.type=D_LENT; if(!ask(m,nullptr))return false; lent_row=m.n==1&&!(m.stride&(m.stride-1))?m.stride:0; lent_plane=m.n==1&&m.size<=4096&&!(m.size&(m.size-1))?(u32)m.size:0; k=m.n==1; HiLogPrint(3,4,0xD001400,"mshbuf","buffers of Android's only: %{public}d",k); return k; }
struct Buffers {
  virtual ~Buffers(){}
  virtual int32_t AllocMem(const AllocInfo&a,BufferHandle*&out)const{ out=nullptr; u32 st,colours; u64 sz; if(!layout(a,&st,&sz,&colours))return BAD; const bool b=bridged(); const int table=b?meta_file():-1; if(b&&table<0)return -6;
    int fd=!b?screen_alloc(a.w,a.h,a.format,a.usage,st,sz):lent()&&!d_store(a.format)?app_plain(sz+65536,true):lent()||d_screen(a.format,a.usage)?app_alloc(a.w,a.h,a.format,a.usage,st,sz):-1; /* a driver may want more behind a linear image than its rows */ if(fd<0)fd=plain_alloc(b?sz:((sz+4095)&~4095ull)+META); if(fd<0){ HiLogPrint(3,6,0xD001400,"mshbuf","%{public}ux%{public}u format %{public}u: %{public}d",a.w,a.h,a.format,errno); if(b)close(table); return -6; }
    auto*h=(BufferHandle*)calloc(1,sizeof(BufferHandle)+3*sizeof(int)); h->fd=fd; h->width=(int)a.w; h->height=(int)a.h; h->stride=(int)st; h->size=(int)sz; h->format=(int)a.format; h->usage=a.usage; if(b){ h->reserveFds=1; h->reserveInts=2; h->reserve[0]=table; h->reserve[1]=BESIDE; h->reserve[2]=(int)colours; } else { void*p=mmap(0,META,PROT_READ|PROT_WRITE,MAP_SHARED,fd,(off_t)((sz+4095)&~4095ull)); if(p!=MAP_FAILED){ for(u32 i=0;i<META/4;i++)((volatile u32*)p)[i]=0; munmap(p,META); } } out=h; return OK; }
  virtual void FreeMem(const BufferHandle&c)const{ auto*h=(BufferHandle*)&c; if(h->virAddr)munmap(h->virAddr,h->size); h->virAddr=nullptr; meta_forget(table_of(*h));
    if(h->fd>=0){ if(lent())app_told(D_FREE,h->fd); else screen_free(h->fd,(u32)h->format,h->usage); }
    if(h->fd>=0)close(h->fd); h->fd=-1; for(u32 i=0;i<h->reserveFds;i++)if(h->reserve[i]>=0)close(h->reserve[i]); free(h); }
  virtual void*Mmap(const BufferHandle&c)const{ auto*h=(BufferHandle*)&c; if(h->virAddr)return h->virAddr; void*p=mmap(0,h->size,PROT_READ|PROT_WRITE,MAP_SHARED,h->fd,0); if(p==MAP_FAILED){ HiLogPrint(3,6,0xD001400,"mshbuf","mmap %{public}d: %{public}d",h->size,errno); return nullptr; } return h->virAddr=p; }
  virtual int32_t Unmap(const BufferHandle&c)const{ auto*h=(BufferHandle*)&c; if(h->virAddr)munmap(h->virAddr,h->size); h->virAddr=nullptr; meta_forget(table_of(*h)); return OK; }
  virtual int32_t FlushCache(const BufferHandle&h)const{ cpu_sync(h.fd,true); return OK; } virtual int32_t InvalidateCache(const BufferHandle&h)const{ cpu_sync(h.fd,false); return OK; }
  virtual int32_t IsSupportedAlloc(const void*,void*)const{ return UNSUPPORTED; }
  virtual int32_t RegisterBuffer(const BufferHandle&h){ if(h.fd>=0&&lent())app_told(D_HOLD,h.fd); return OK; } // called for every buffer a program gets, its own ones too; FreeMem ends it
  virtual int32_t SetMetadata(const BufferHandle&h,u32 key,const Vec<u8>&v){ Table t(table_of(h),h.size,beside(h)); if(!t.k)return FAIL; if(v.size()>sizeof(Meta::One::data))return BAD; return t.set(key,v.b,(u32)v.size())?OK:-6; }
  virtual int32_t GetMetadata(const BufferHandle&h,u32 key,Vec<u8>&v){ Table t(table_of(h),h.size,beside(h)); if(!t.k)return FAIL; u32 w[126]; const int n=t.get(key,w); if(n<0)return n==-1?UNSUPPORTED:FAIL; v.resize((size_t)n); if(n)memcpy(v.b,w,(size_t)n); return OK; }
  virtual int32_t ListMetadataKeys(const BufferHandle&h,Vec<u32>&v){ Table t(table_of(h),h.size,beside(h)); if(!t.k)return FAIL; u32 w[15]; const int n=t.keys(w); if(n<0)return FAIL; v.resize((size_t)n); if(n)memcpy(v.b,w,(size_t)n*4); return OK; }
  virtual int32_t EraseMetadataKey(const BufferHandle&h,u32 key){ Table t(table_of(h),h.size,beside(h)); if(!t.k)return FAIL; t.erase(key); return OK; }
  virtual int32_t GetImageLayout(const BufferHandle&h,Layout&l)const{ auto&v=l.planes; u32 st=(u32)h.stride,y=(u32)uv_at(h); int f=h.format; l.format=(u32)f; if(f==24||f==25){ v.resize(3); v.b[0]={0,1,st}; v.b[f==24?1:2]={y,2,st}; v.b[f==24?2:1]={y+1,2,st}; return OK; } if(f==35||f==36){ v.resize(3); v.b[0]={0,2,st}; v.b[f==35?1:2]={y,4,st}; v.b[f==35?2:1]={y+2,4,st}; return OK; } v.resize(1); v.b[0]={0,bpp(f),st}; return OK; }
  virtual int32_t IsSupportAllocPassthrough(const AllocInfo&)const{ return OK; } // every process allocates for itself: no round trip to allocator_host
  virtual int32_t ReAllocMem(const AllocInfo&a,const BufferHandle&,BufferHandle*&out)const{ return AllocMem(a,out); }
  virtual int32_t CloneDmaBufferHandle(const BufferHandle&,BufferHandle*&)const{ return UNSUPPORTED; }
};
EXPORT Buffers*CreateDisplayBufferVdi(){ return new Buffers; }
EXPORT void DestroyDisplayBufferVdi(Buffers*b){ delete b; }
