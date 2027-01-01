// What HarmonyOS' side (allocator, display driver) and the Android app say to each other over one socket (packets, files travel with them).
#pragma once
typedef __UINT64_TYPE__ u64; typedef __INT64_TYPE__ i64_; typedef __UINT32_TYPE__ u32; typedef __UINT8_TYPE__ u8;
#define MSHDISP "/dev/unix/socket/mshdisp"
enum { D_ALLOC=1, D_FREE, D_DISPLAY, D_SHOW, D_HELLO, D_VSYNC, D_DONE, D_AUDIO, D_VIDEO, D_POWER, D_CAMERA, D_MIC, D_PLAIN, D_VIBRATOR, D_LIGHT, D_SENSOR, D_WIFI, D_GPS, D_FAILED, D_VULKAN, D_PENDING, D_LENT, D_HOLD };  // D_CAMERA: CMsg (cam.h); D_VIBRATOR: VibMsg (vib.h); D_SENSOR: SenCmd/SenEv (sen.h); D_WIFI: WifiCmd (wifi.h); D_GPS: GpsCmd/GpsFix (gps.h); D_VULKAN: the Android Vulkan bridge (drivers/vkbridge)
// D_POWER n: 0 HarmonyOS' screen is on, else off; D_LIGHT n: how bright HarmonyOS wants the panel; w: which screen
// D_DISPLAY n: which screen this connection is for, 0 the only one or the inner one of a phone that folds, 1 its outer one; each has its own connection for its pictures and answers.
// Answered by D_HELLO w, h, hz, dpi, n: how many screens there are. The beat (D_VSYNC) comes once, over the first connection, for both
// D_DISPLAY fmt: how pictures are acknowledged where no GPU driver of HarmonyOS' side can make fences (the bridge). 0: by D_DONE and a fence of its own, 1: by D_DONE or D_FAILED, for which it waits,
// 2: like 1, and a sync file for each picture comes at once with D_PENDING. D_HELLO fmt: which of them it will be
// D_ALLOC: answered with the length of a row and the size that Android's allocator chose (stride, size)
struct DTimeline {
    int (*enqueue)(DTimeline*, u64);
    bool (*release)(DTimeline*, u64, bool);
    void (*detach)(DTimeline*);
};
// D_LENT: does the GPU's driver take nothing but buffers of Android's, which the app has to lend it (drivers/vkbridge/lent.h)? -> n: 1 or 0, stride: the rows of its linear images are multiples of so many bytes, size: the second plane of one begins at a multiple of so many. If so, the app makes all buffers and counts who holds them:
// D_HOLD seq: the program that says so holds that buffer (its number as in D_FREE), until its D_FREE or its end. D_PLAIN n: 1: this memory is to be lent, too
// D_PLAIN size: memory of so many bytes for a picture that is never shown -> its file. Asked for where the phone has no /dev/dma_heap (kernels before 5.10, which had ION); it lives as long as its files.
enum { D_MAXL=12, D_META=8192 };
struct DLayer { u64 ino; int dst[4],crop[4]; float alpha; u32 fmt,flags,color; int fence; float over; };  // flags 1: plain colour, 2: opaque, 4 and 8: quarter turns clockwise, 0 to 3; fence: index of its file or -1; over: how much brighter than an ordinary white the picture's own white is (HDR), 0 or 1: not at all
struct DMsg { u32 type,n; u64 seq; int w,h,hz,dpi; u32 fmt,stride; u64 usage,size; DLayer l[D_MAXL]; };
#define D_HEAD (__builtin_offsetof(DMsg,l))
// Where the colours of a video picture begin (formats 24, 25, 35, 36): behind an even number of rows. Where the GPU's driver has them at a round address (D_LENT), the allocator leaves a gap of less than a page before them, which makes the picture's size that much larger
static inline u64 d_colours(u64 stride,u64 height,u64 size){ const u64 y=stride*((height+1)&~1ull),all=y+y/2; return size>all&&size-all<4096?y+size-all:y; }
static inline u32 d_bpp(u32 f){ switch(f){ case 0:case 40:return 1; case 3:case 4:case 5:case 6:case 7:case 8:case 9:case 10:case 14:case 15:case 16:case 17:case 18:case 21:case 30:case 31:case 32:case 33:case 41:return 2; case 13:return 3; case 39:return 8; } return 4; }
// The length of a row as Android's allocator makes it. It avoids multiples of 2048 bytes (its own choice there is much longer), and a buffer whose rows it wants longer cannot be shown.
static inline u32 d_row(u32 bytes,u32 bpp){ u32 a=bpp==8?512:256,s=(bytes+a-1)&~(a-1); return s&2047?s:s+a; }
static inline u32 d_pixel_row(u32 bytes,u32 bpp){ u32 a=bpp==8?256:128; return (bytes+a-1)&~(a-1); }
// Pictures the CPU reads and that are not for composition are never shown directly. Their rows are as long as HarmonyOS expects, multiples of 64 bytes, the least the GPU takes:
// some programs take a picture for rows without a gap without asking. With longer rows HiShell's icon (512 wide) and that of the tips (small, in a notification) came out as stripes.
// The GPU's snapshots of windows (read by the CPU, never written by it) must be among them: PixelMap::clone puts the copy, which the CPU writes, into new memory with the row length of the original.
// While that was longer, the copy of a 720x1600 snapshot ran over the end after 1500 rows, and the lock screen and the home screen (sceneboard) crashed.
static inline u32 d_tight(u32 bytes,u32 bpp){ u32 a=bpp==8?128:64; return (bytes+a-1)&~(a-1); }
static inline bool d_plain(u64 usage){ return !(usage&1u<<10)&&((usage&3)==3||((usage&1)&&(usage&1u<<8)&&!(usage&1u<<6))); }
static inline u32 d_android(u32 f){ switch(f){ case 3:return 4; case 11:return 2; case 12:return 1; case 34:return 0x2b; case 39:return 0x16; } return 0; } // HarmonyOS' pixel format -> Android's, 0: the app does not allocate it
// Where the GPU can be given Android's buffers only (the Maleoon behind the bridge), the pictures that are never shown have to be such, too. With blue first (19, 20) they lie in one that has red first: the bridge looks at it in the right order
static inline u32 d_store(u32 f){ return f==19||f==20?1:d_android(f); }
static inline bool d_screen(u32 fmt,u64 usage){ return d_android(fmt)&&!d_plain(usage)&&(usage&(1u<<6|1u<<10|1u<<8)); } // may be shown: memory for the screen, for composition or drawn by the GPU
// sound: D_AUDIO w: Hz, h: channels, fmt: AAudio's format, stride: bytes per frame, n: frames per write -> the ring's file, size: its length. Samples start at 4096; counters are in frames and run over
// D_MIC: like D_AUDIO the other way round, Android writes (wr) and HarmonyOS' driver reads (rd); tick changes when there is more
struct DRing { u32 wr,rd,tick,cap,hw,dead,last,skip,skips,fill; }; // fill: so many frames the driver keeps in the ring, Android's side sets it; tick: changes when some were taken; hw: frames still inside Android; last: play the rest even if it is little; skip: throw away what is before
// video: D_VIDEO fmt: 0 H.264, 1 HEVC, 2 more: films are made, not shown, size: length of the memory for the bitstream (its file travels along) -> n: 0 when there is a decoder. From then on only VMsg, one answer each.
enum { V_OPEN, V_IN, V_OUT, V_FLUSH, V_CLOSE, V_SHM, V_SET };            // V_OUT carries the file of the picture's memory
// making films: V_IN carries the picture's file, V_OUT fills the shared memory (size, pts, flags: 1 key picture, 2 what goes before the first). V_SET: w, h, color: the pictures' format, size: bits per second,
// uv: pictures per second * 65536, stride: pictures from one key picture to the next, wait: 2 for the same rate all the time, ready: colours (range<<24|primaries<<16|transfer<<8|matrix), flags 1: a key picture now
enum { VS_NONE=0, VS_PIC=1, VS_END=2, VS_BUSY=3 };                       // status; negative: broken
struct VMsg { u32 op,color,flags,eos; i64_ pts; u64 size,uv; int w,h,stride,status,ready,inflight,err,wait; };
