// SPDX-License-Identifier: BSD-2-Clause AND MIT
// Origin: Linux v6.12 intel_color_regs.h and intel_color.c (MIT), TGL
// output CSC register addresses and full-to-limited coefficient encoding.
// Notices: licenses/XeGfx-HDMI-references.txt.
// Only the independent output CSC bank on pipe B; no gamma, pipe CSC,
// A-panel or pixel-memory changes. Caller owns a disabled pipe B.
#pragma once
#include "xefb_hdmi_packet.h"
namespace XeRgb {
constexpr uint32_t Mode=0x49128u, Enable=1u<<30, PipeEnable=1u<<31;
constexpr unsigned Count=12;
constexpr uint32_t reg(unsigned i){return 0x49150u+4u*i;}
constexpr uint32_t scale=(235u-16u)<<4; // exponent 0, 12-bit coefficient encoding
constexpr uint32_t offset=16u<<4;
constexpr uint32_t values[Count]={
    scale<<16,0,scale,0,0,scale<<16,0,0,0,offset,offset,offset
};
struct Policy {
    bool qs=false,limited=false;
    unsigned q=0;
    XePacket::RgbRange range=XePacket::RgbRange::Full;
};
inline Policy choose(bool hdmi,unsigned mode,bool qs){
    Policy p{};
    if(!hdmi)return p; // DVI always full RGB, no infoframe
    p.qs=qs;p.range=XePacket::selectRgbRange(mode,qs);
    p.limited=p.range==XePacket::RgbRange::Limited;
    p.q=XePacket::quantizationCode(mode,qs,p.range);
    return p;
}
inline uint32_t modeWord(uint32_t old,bool limited){
    return (old&~(Enable|PipeEnable))|(limited?Enable:0u);
}
struct Output {
    uint32_t saved[Count]={};
    bool captured=false,dirty=false;
    template<class IO> bool capture(IO& io){
        if(dirty)return false;
        captured=false;
        for(unsigned i=0;i<Count;++i){
            saved[i]=io.read(reg(i));
            if(saved[i]==~0u)return false;
        }
        captured=true;return true;
    }
    template<class IO> bool program(IO& io){
        if(!captured||dirty)return false;
        dirty=true;
        for(unsigned i=0;i<Count;++i)io.write(reg(i),values[i]);
        for(unsigned i=0;i<Count;++i)if(io.read(reg(i))!=values[i])return false;
        return true;
    }
    template<class IO> bool restore(IO& io){
        if(!dirty)return true;
        if(!captured)return false;
        for(unsigned i=0;i<Count;++i)io.write(reg(i),saved[i]);
        for(unsigned i=0;i<Count;++i)if(io.read(reg(i))!=saved[i])return false;
        dirty=false;return true;
    }
};
}
