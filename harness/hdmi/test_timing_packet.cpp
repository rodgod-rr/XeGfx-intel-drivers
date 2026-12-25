// SPDX-License-Identifier: BSD-2-Clause
#include "xefb_hdmi_timing.h"
#include "xefb_hdmi_packet.h"
#include <cassert>
#include <cstdio>
int main() {
    uint32_t c0=0,c1=0;
    assert(XeTiming::pll(1,c0,c1)&&c0==0x001001d0&&c1==0xe84);
    assert(XeTiming::pll(2,c0,c1)&&c0==0x009401d3&&c1==0x520);
    assert(XeTiming::pll(3,c0,c1)&&c0==0x001001d0&&c1==0x1a84);
    assert(XeTiming::pll(4,c0,c1)&&c0==0x001001d0&&c1==0xe84);
    assert(!XeTiming::pll(0,c0,c1)&&!XeTiming::pll(XeTiming::Count+1,c0,c1));
    assert(XeTiming::line(XeTiming::get(1))==119);
    assert(XeTiming::line(XeTiming::get(2))==168);
    assert(XeTiming::line(XeTiming::get(3))==178);
    assert(XeTiming::line(XeTiming::get(4))==143);
    for(unsigned id=1;id<=XeTiming::Count;++id){
        const auto& m=XeTiming::get(id);
        assert(m.h<=1920&&m.v<=1080&&m.h<m.hs&&m.hs<m.he&&m.he<=m.ht);
        assert(m.v<m.vs&&m.vs<m.ve&&m.ve<=m.vt&&m.khz<=148500);
        assert(XeTiming::pll(id,c0,c1));
        uint32_t words[8]={};XePacket::avi(words,id);
        uint8_t b[32]={};for(unsigned j=0;j<32;++j)b[j]=uint8_t(words[j/4]>>(8*(j%4)));
        assert(b[0]==0x82&&b[1]==2&&b[2]==13&&b[3]==0);
        unsigned ck=0;for(unsigned j=0;j<18;++j)ck+=b[j];
        assert(!(ck&255)&&b[8]==m.vic&&b[6]==(m.aspect<<4));
    }
    std::printf("HDMI timing/AVI: %u modes, PLL and checksum passed.\n",XeTiming::Count);
}
