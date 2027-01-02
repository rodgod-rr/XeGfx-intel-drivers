// SPDX-License-Identifier: BSD-2-Clause
#include "xefb_hdmi_present.h"
#include <cassert>
#include <cstdio>
#include <cstring>
#include <vector>
using namespace XeHdmiPresent;
static unsigned align512(unsigned n){return (n+511u)&~511u;}
static void check(unsigned w,unsigned h,unsigned pitch){
 const unsigned dp=unsigned(Pitch),row=w*4u;
 std::vector<uint8_t> source(uint64_t(h)*pitch,0xcc),dest(Bytes,0x7e),linear(uint64_t(h)*row);
 // Independent reference tiled writer, including source padding sentinels.
 for(unsigned y=0;y<h;++y)for(unsigned x=0;x<row;++x){
   const auto v=uint8_t((y*11u+x*7u+(x>>9))&255u);
   linear[uint64_t(y)*row+x]=v;
   const uint64_t t=(uint64_t(y/8)*pitch/512+x/512)*4096+(y%8)*512+x%512;
   assert(t<source.size());source[t]=v;
 }
 const auto original=source;
 const auto copy=plan((uintptr_t)source.data(),source.size(),w,h,pitch,
                      (uintptr_t)dest.data(),dest.size(),w,h,dp);
 assert(canUntile(copy,w,h,pitch,dp));
 uint64_t count=0;
 visibleTileSpans(w,h,pitch,dp,[&](uint64_t dst,uint64_t src,unsigned n){
    assert(n>0&&n<=512&&src+n<=source.size()&&dst+n<=dest.size());
    assert(dst%dp+n<=row);std::memcpy(dest.data()+dst,source.data()+src,n);count+=n;
 });
 assert(count==uint64_t(row)*h&&source==original);
 for(unsigned y=0;y<h;++y){
    assert(std::memcmp(dest.data()+uint64_t(y)*dp,linear.data()+uint64_t(y)*row,row)==0);
    for(unsigned x=row;x<dp;++x)assert(dest[uint64_t(y)*dp+x]==0x7e);
 }
 for(uint64_t i=uint64_t(dp)*h;i<dest.size();++i)assert(dest[i]==0x7e);
}
int main(){
 check(640,480,align512(640*4));check(1280,720,align512(1280*4));
 check(1360,768,align512(1360*4));check(1600,900+4,align512(1600*4));
 check(1920,1080,7680);check(1920,1080,8192);
 constexpr uint64_t src=0x10000000,dst=0x20000000;
 assert(!canUntile(Same,1920,1080,7680,7680));
 assert(!canUntile(Reject,1920,1080,7680,7680));
 assert(!canUntile(Rows,1360,768,5440,7680));
 assert(!canUntile(Rows,1360,769,5632,7680));
 assert(!canUntile(Rows,1920,1080,7168,7680));
 assert(!canUntile(Rows,1920,1080,7680,7676));
 assert(!canUntile(Rows,1921,1080,8192,7680));
 assert(!canUntile(plan(src,Bytes-1,1920,1080,7680,dst,Bytes,1920,1080,7680),1920,1080,7680,7680));
 assert(!canUntile(plan(dst,Bytes,1920,1080,7680,dst,Bytes,1920,1080,7680),1920,1080,7680,7680));
 assert(!canUntile(plan(dst-512,Bytes,1920,1080,7680,dst,Bytes,1920,1080,7680),1920,1080,7680,7680));
 assert(!canUntile(plan(src,Bytes,1920,1080,7680,dst,Bytes,1360,768,7680),1920,1080,7680,7680));
 std::puts("HDMI mirror: six X-tile images byte-exact; source immutable, destination padding/tail preserved; invalid stride/height, extent, alias/overlap and geometry rejected.");
}
