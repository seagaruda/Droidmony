// c++ -std=c++20 tests/rgba.cc -o /tmp/rgba && /tmp/rgba
#include <cassert>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include "../protocol/disp.h"
#include "../native/rgba.h"

int main(){
  assert(rgba_fits(862,1920,3456,3456*1920));
  assert(!rgba_fits(862,1920,3456,3456*1920-1));
  assert(!rgba_fits(862,1920,3447,3456*1920));
  assert(!rgba_fits(861,1920,3456,3456*1920));
  assert(!rgba_fits(862,1919,3456,3456*1920));
  assert(!rgba_fits(0,2,8,16) && !rgba_fits(2,2,-8,16));
  assert(nv12_size(4,4,6,6,48)==48);
  assert(nv12_size(4,4,6,6,46)==46);
  assert(!nv12_size(4,4,6,6,45));
  assert(!nv12_size(4,4,3,6,48) && !nv12_size(4,4,6,3,48));
  assert(!nv12_size(4,4,-1,6,48) && !nv12_size(4,4,6,-1,48));
  // Two padded rows of red and blue, then black, white, red and blue.
  const u8 in[4][20]={
    {255,0,0,0, 255,0,0,255, 0,0,255,0, 0,0,255,255},
    {255,0,0,0, 255,0,0,255, 0,0,255,0, 0,0,255,255},
    {0,0,0,255, 255,255,255,255, 255,0,0,0, 0,0,255,255},
    {255,255,255,0, 0,0,0,0, 0,0,255,0, 255,0,0,255}
  };
  u8 out[8][6]; memset(out,0xaa,sizeof out);
  rgba_nv12(&in[0][0],20,&out[0][0],6,&out[6][0],4,4);
  const u8 expected[8][4]={
    {63,63,32,32},{63,63,32,32},{16,235,63,32},{235,16,32,63},
    {170,170,170,170},{170,170,170,170},{102,240,240,118},{128,128,171,179}
  };
  for(int y=0;y<8;y++){
    assert(!memcmp(out[y],expected[y],4));
    assert(out[y][4]==0xaa && out[y][5]==0xaa);
  }
  puts("RGBA to NV12: ok");
}
