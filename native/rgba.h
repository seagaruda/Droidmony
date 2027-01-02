// Screen recordings arrive as RGBA8888. MediaCodec takes NV12, with one
// interleaved U,V pair per 2x2 block. Both strides are in bytes.
#pragma once
static inline bool rgba_fits(int w,int h,int stride,u64 size){
  return w>0 && h>0 && !((w|h)&1) && stride>0 && (u64)stride>=4*(u64)w && (u64)stride*h<=size;
}

// A codec may omit the padding after the last visible chroma row.
static inline size_t nv12_size(int w,int h,int stride,int slice,size_t cap){
  if(w<=0||h<=0||((w|h)&1)||stride<w||slice<h)return 0;
  size_t full=(size_t)stride*((size_t)slice+h/2);
  size_t visible=full-(stride-w);
  return cap>=full?full:cap>=visible?visible:0;
}

static void rgba_nv12(const u8 *s,size_t ss,u8 *d,size_t ds,u8 *uv,int w,int h){
  // BT.709, limited range. Average the four colours before rounding chroma.
  for(int y=0;y<h;y+=2){
    const u8 *a=s+y*ss,*b=a+ss;
    u8 *p=d+y*ds,*q=p+ds,*c=uv+(y/2)*ds;
    for(int x=0;x<w;x+=2,a+=8,b+=8){
      auto luma=[](const u8 *v){ return 16+((47*v[0]+157*v[1]+16*v[2]+128)>>8); };
      p[x]=luma(a); p[x+1]=luma(a+4); q[x]=luma(b); q[x+1]=luma(b+4);
      int r=a[0]+a[4]+b[0]+b[4],g=a[1]+a[5]+b[1]+b[5],bl=a[2]+a[6]+b[2]+b[6];
      c[x]=128+((112*bl-26*r-86*g+512)>>10);
      c[x+1]=128+((112*r-102*g-10*bl+512)>>10);
    }
  }
}
