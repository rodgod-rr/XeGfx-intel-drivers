#include "xefb_hdmi_modes.h"
#include "xefb_hdmi_eld.h"
#include "xefb_hdmi_modeswitch.h"
#include <cassert>
#include <cstdint>
#include <iostream>
#include <map>
#include <vector>

struct Io {
    std::map<uint32_t,uint32_t> v;
    std::vector<uint32_t> writes;
    uint32_t skip=~0u; unsigned skipCount=0;
    Io(){
        using namespace XeMirror;
        v[0x7027c]=0x06890400;v[0x7017c]=0x06a9068a;
        v[0x70180]=0x84000008;v[0x70190]=0x0437077f;v[0x70188]=0x78;
        v[0x45008]=STATE;v[0x44fe8]=STATE;v[0x46010]=0xcc000000;
        v[MUX]=0x800;v[W]=3;v[PIPE]=0x24;v[BUF]=IDLE;
        v[0x70008]=EN|STATE;v[0x64000]=EN;
        v[0x51004]=0x40000000;v[0x45404]=0xff;
        v[HPD]=1u<<17;v[COMP]=EN;
        v[XeRgb::Mode]=0x20000000;
        for(unsigned i=0;i<XeRgb::Count;++i)v[XeRgb::reg(i)]=i+0x100;
        for(unsigned i=0;i<4;++i)v[tx(5,i)]=0x80000000;
    }
    uint32_t read(uint32_t r){return v[r];}
    void write(uint32_t r,uint32_t x){
        using namespace XeMirror;
        writes.push_back(r);
        if(r==skip&&skipCount){--skipCount;return;}
        if(r==XeHdmiPll::EN)x|=(x&XeHdmiPll::PWR?XeHdmiPll::PSTATE:0)|(x&XeHdmiPll::PLL?XeHdmiPll::LOCK:0);
        if(r==PIPE)x=(x&~STATE)|(x&EN?STATE:0);
        if(r==BUF)x=(x&~IDLE)|(x&EN?0:IDLE);
        if(r==W)x=(x&~4u)|(x&8u?4u:0u);
        if(r==TX5G)for(unsigned i=0;i<4;++i)v[tx(5,i)]=x;
        if(r==PSURF)v[PLIVE]=x;
        v[r]=x;
    }
    void delay(){} void pause(){}
    bool cscWrites()const{
        for(auto r:writes)if(r>=XeRgb::reg(0)&&r<=XeRgb::reg(11))return true;
        return false;
    }
    void assertRestored(){
        for(unsigned i=0;i<XeRgb::Count;++i)assert(read(XeRgb::reg(i))==i+0x100);
        assert(read(XeRgb::Mode)==0x20000000);
    }
};
static void sum(uint8_t *b){unsigned v=0;for(unsigned i=0;i<127;++i)v+=b[i];b[127]=uint8_t(0u-v);}
static void base(uint8_t *b,unsigned count){
    b[0]=b[7]=0;for(unsigned i=1;i<=6;++i)b[i]=255;
    b[18]=1;b[19]=4;b[20]=0x80;b[126]=uint8_t(count);
    sum(b);
}
static void cta(uint8_t *b,uint8_t qs){
    b[0]=2;b[1]=3;b[2]=15;b[3]=0x40;
    b[4]=0x41;b[5]=16;
    b[6]=0x65;b[7]=3;b[8]=12;b[9]=0;b[10]=0;b[11]=0;
    b[12]=0xe2;b[13]=0;b[14]=qs;sum(b);
}
int main(){
    using namespace XeMirror;
    using namespace XePacket;
    for(unsigned i=1;i<=XeTiming::Count;++i){
        const bool lim=XeTiming::get(i).vic>1;
        auto p=XeRgb::choose(true,i,false);
        assert(p.limited==lim&&p.q==(lim?1u:2u));
        assert(!XeRgb::choose(true,i,true).limited);
        assert(!XeRgb::choose(false,i,false).limited&&XeRgb::choose(false,i,false).q==0);
        uint32_t w[8];XePacket::avi(w,i,false,p.range);
        assert(((w[1]>>26)&3)==p.q);
        unsigned check=0;for(unsigned j=0;j<18;++j)if(j!=3)check+=(w[j/4]>>(8*(j%4)))&255;
        assert((check&255)==0);
    }
    assert(XeRgb::scale==0x0db0&&XeRgb::offset==0x0100);
    uint8_t e[384]={};base(e,2);cta(e+128,0x80); // YQ only: NOT QS
    assert(XeModes::validEdid(e,256)&&XeModes::hdmiSink(e,256)&&!XeModes::rgbQuantRangeSelectable(e,256));
    cta(e+128,0x40);assert(XeModes::rgbQuantRangeSelectable(e,256));
    e[256]=0x70;sum(e+256);assert(XeModes::rgbQuantRangeSelectable(e,384));
    e[128]=0x70;sum(e+128);cta(e+256,0x40);
    assert(XeModes::validEdid(e,384)&&XeModes::rgbQuantRangeSelectable(e,384));
    XeEld::Data eld;assert(XeEld::make(e,384,eld));
    e[258]=6;e[260]=0x5f;sum(e+256);assert(!XeModes::validEdid(e,384)&&!XeModes::rgbQuantRangeSelectable(e,384));
    const uint32_t wm=0x80004011;
    // Full activation, limited activation and clean restoration, no A writes.
    for(unsigned mode: {XeTiming::FHD60,XeTiming::DMT,XeTiming::HD60,XeTiming::FHD50})
        for(bool native:{false,true})for(bool qs:{false,true}){
            Io io;Session s;
            const bool limited=native&&!qs&&XeTiming::get(mode).vic>1;
            auto t=begin(io,s,0,0x78,wm,native,false,mode,qs);
            assert(t.status==OK&&s.running);
            assert(io.cscWrites()==limited&&bool(t.csc&XeRgb::Enable)==limited);
            assert(t.q==(native?(limited?1u:2u):0u));
            assert(finish(io,s).status==OK&&!s.dirty&&!s.failed);
            io.assertRestored();
            for(auto r:io.writes)assert(r!=0x49028&&!(r>=0x49050&&r<=0x4907c));
        }
    // Failed output coefficient readback rolls back before pipe enable.
    {Io io;Session s;io.skip=XeRgb::reg(2);io.skipCount=1;
     assert(begin(io,s,0,0x78,wm,true,false,1,false).status==PacketFailed);
     assert(!s.dirty&&!s.failed);io.assertRestored();}
    // Failed CSC enable readback also rolls back.
    {Io io;Session s;io.skip=XeRgb::Mode;io.skipCount=1;
     assert(begin(io,s,0,0x78,wm,true,false,1,false).status==PacketFailed);
     assert(!s.dirty&&!s.failed);io.assertRestored();}
    // Invalid baseline refuses before first write.
    {Io io;Session s;io.v[XeRgb::reg(1)]=~0u;
     assert(begin(io,s,0,0x78,wm,true,false,1,false).status==PacketFailed&&io.writes.empty());}
    // Failure restoring a limited matrix is sticky: no reuse.
    {Io io;Session s;assert(begin(io,s,0,0x78,wm,true,false,1,false).status==OK);
     io.skip=XeRgb::reg(2);io.skipCount=1;assert(finish(io,s).status==CleanupFailed&&s.dirty&&s.failed);}
    // Modeset uses the same verified QS, transitions limited -> full -> limited.
    for(bool qs:{false,true}){
        Io io;Session s;const uint32_t pinned=0x1140000;
        assert(begin(io,s,0,0x78,wm,true,false,1,qs).status==OK);
        auto latch=[&](){io.write(PSURF,pinned);return true;};
        auto commit=[](unsigned){return true;};
        assert(latch());
        assert(XeModeSwitch::run(io,s,pinned,1,2,wm,wm,latch,commit)==XeModeSwitch::Applied);
        assert(s.qs==qs&&s.t.q==2&&!(s.t.csc&XeRgb::Enable));
        assert(XeModeSwitch::run(io,s,pinned,2,1,wm,wm,latch,commit)==XeModeSwitch::Applied);
        assert(s.qs==qs&&s.t.q==(qs?2u:1u)&&bool(s.t.csc&XeRgb::Enable)==!qs);
        assert(finish(io,s).status==OK);io.assertRestored();
    }
    std::cout<<"V51A: all 38 RGB policies, AVI checksums, QS/YQ, multi-CTA prefix and ELD, 16 complete B transactions, rollback, sticky cleanup and mode transitions passed.\n";
}
