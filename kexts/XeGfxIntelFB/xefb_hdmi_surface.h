// SPDX-License-Identifier: BSD-2-Clause
// Origin: original XeGfx HDMI contribution, BSD-2-Clause; V51B was the contributor’s earlier Dell-specific HDMI experiment, not an upstream version.
// Independent linear scanout surface bounds.
#pragma once
#include <stdint.h>
namespace XeSurface {
constexpr uint32_t WIDTH=1920,HEIGHT=1080,PITCH=WIDTH*4,BYTES=PITCH*HEIGHT;
constexpr uint32_t A_LIVE=0x701ac,B_LIVE=0x711ac,B_SURF=0x7119c,
    A_STRIDE=0x70188,B_STRIDE=0x71188,B_CTL=0x71180,B_PIPE=0x71008,HPD=0xc4000,TOP=0xfff60000u;
enum Result {OK,Refused,MapFailed,FetchFailed,Removed,RestoreFailed,UnmapFailed};
struct Trace {uint32_t status=Refused,offset=0,oldA=0,oldB=0,shown=0,restored=0,frames=0;};
inline bool range(uint64_t off,uint32_t a){
    return off&&!(off&0x3ffffu)&&off<TOP&&BYTES<=TOP-off&&
        (off>=uint64_t(a)+BYTES||off+BYTES<=a);
}
template<class IO> bool waitLive(IO &io,uint32_t off){
    for(unsigned i=0;i<100;++i){if(io.read(B_LIVE)==off)return true;io.delay();}
    return false;
}
}
