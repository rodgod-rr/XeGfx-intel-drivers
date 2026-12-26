// SPDX-License-Identifier: BSD-2-Clause AND MIT
// Origin: Linux v6.12 intel_ddi.c, intel_dpll_mgr.c, intel_combo_phy_regs.h,
// intel_display.c, intel_display_power_well.c and intel_color_regs.h (MIT,
// register fields/ordering); original bounded XeGfx transaction.
// Notices: licenses/XeGfx-HDMI-references.txt.
// A fixed DDI B / Pipe B link transaction; board and PHY profile admitted by caller.
// Linux v6.12 intel_ddi.c, intel_combo_phy_regs.h, intel_dpll_mgr.c,
// intel_display.c, intel_display_power_well.c, intel_color_regs.h.
// Uses B plane only. Caller holds A GOP and has moved its DDB to slice2.
#pragma once
#include <stdint.h>
#include "xefb_hdmi_packet.h"
#include "xefb_hdmi_rgb.h"
namespace XeHdmiPll {
constexpr uint32_t EN=0x46014,C0=0x16428c,C1=0x164290;
constexpr uint32_t PWR=1u<<27,PSTATE=1u<<26,PLL=1u<<31,LOCK=1u<<30;
}
namespace XeMirror {
constexpr uint32_t MUX=0x164280, W=0x45454, TCLK=0x46144, FUNC=0x61400,
    PIPE=0x71008, BUF=0x64100, CL5=0x6c014, CL10=0x6c028,
    TX5G=0x6c694, COMP=0x6c100, BOTTOM=0x71034, HPD=0xc4000;
constexpr uint32_t EN=1u<<31, STATE=1u<<30, IDLE=1u<<7;
constexpr uint32_t regs[]={0x61000,0x61004,0x61008,0x6100c,0x61010,0x61014,
    0x61028,0x6102c,0x6101c,0x71030,BOTTOM};
constexpr uint32_t pair(unsigned first,unsigned last){return ((last-1)<<16)|(first-1);}
constexpr uint32_t vals[]={pair(1920,2200),pair(1920,2200),pair(2008,2052),
    pair(1080,1125),pair(1080,1125),pair(1084,1089),0,0,((1920-1)<<16)|(1080-1),0x100,0};
constexpr uint32_t vals1360[]={pair(1360,1792),pair(1360,1792),pair(1424,1536),
    pair(768,795),pair(768,795),pair(771,777),0,0,((1360-1)<<16)|(768-1),0x100,0};
constexpr uint32_t pcs(unsigned i){return 0x6c804+0x100*i;}
constexpr uint32_t tx(unsigned dw,unsigned i){return 0x6c880+4*dw+0x100*i;}
enum Result { OK, Refused, PowerFailed, PLLFailed, DdiPowerFailed, PhyFailed, PipeFailed, BufferFailed, Removed, CleanupFailed, PlaneFailed, PacketFailed };
struct Trace { uint32_t status=Refused,phase=0,pll=0,well=0,pipe=0,port=0,line1=0,line2=0,post=0,surf=0,live=0,link=0,dip=0,hdmi=0,pcm=0,qs=0,range=0,q=0,csc=0; };
template<class IO> bool poll(IO &io,uint32_t r,uint32_t mask,uint32_t wanted) {
    for(unsigned i=0;i<=20;++i){uint32_t v=io.read(r);if(v==~0u)return false;if((v&mask)==wanted)return true;if(i<20)io.delay();}
    return false;
}
template<class IO> bool valid(IO &io,uint32_t r,uint32_t mask,uint32_t expected) {
    uint32_t v=io.read(r);return v!=~0u && (v&mask)==expected;
}
constexpr uint32_t PCTL=0x71180, PSURF=0x7119c, PLIVE=0x711ac, DDB=0x7127c;
constexpr uint32_t planeRegs[]={0x71188,0x7118c,0x71190,0x711a4,0x711cc,DDB,0x45274,
    0x71240,0x71244,0x71248,0x7124c,0x71250,0x71254,0x71258,0x7125c,0x71268,0x4ac80,0x49128};
static inline bool ddbPlan(uint32_t p,uint32_t c,uint32_t &newP,uint32_t &newC) {
    unsigned ps=p&0xfff,pe=(p>>16)&0xfff,cs=c&0xfff,ce=(c>>16)&0xfff;
    // Existing panel's plane/cursor both contained in slice1. Slice2 must be
    // disjoint, and TGL's A+B mapping assigns A to S2 and B to S1.
    if((p&0xf000f000u)||(c&0xf000f000u)||ps!=0||pe<255||pe+1!=cs||ce<cs||ce>=1024)return false;
    newP=p+0x04000400u;newC=c+0x04000400u;return true;
}
static inline bool config(uint32_t &c0,uint32_t &c1,unsigned mode=1) {
    return XeTiming::pll(mode,c0,c1);
}
struct Session {
    Trace t{};
    uint32_t stride=0,pllA=0,mux=0,pw=0,clk=0,pipe=0,port=0,func=0,aPipe=0,aPort=0,old0=0,old1=0;
    uint32_t cl5=0,cl10=0,dw5=0,p[4]={},d2[4]={},d4[4]={},d7[4]={},saved[sizeof(regs)/sizeof(regs[0])]={};
    uint32_t oldCtl=0,oldSurf=0,oldPlane[sizeof(planeRegs)/sizeof(planeRegs[0])]={};
    uint32_t oldDip=0,oldGcp=0,oldAvi[8]={};bool packets=false,native=false;
    bool qs=false;XeRgb::Output output{};
    bool planeSetup=false,planeActive=false,power=false,pllCfg=false,pll=false,routed=false,ddip=false,
         transclk=false,phy=false,timings=false,fun=false,active=false,buffer=false,running=false,dirty=false,failed=false;
};
template<class IO> Trace finish(IO &io, Session &s);
template<class IO> Trace begin(IO &io,Session &s,uint32_t surf,uint32_t stride,uint32_t wm,bool native=false,bool pcm=false,unsigned mode=1,bool qs=false) {
    if(s.dirty||s.running||s.failed||!XeTiming::valid(mode)) {Trace t;return t;}
    const auto &tim=XeTiming::get(mode);
    const uint32_t timingsForMode[]={pair(tim.h,tim.ht),pair(tim.h,tim.ht),pair(tim.hs,tim.he),
        pair(tim.v,tim.vt),pair(tim.v,tim.vt),pair(tim.vs,tim.ve),0,0,((tim.h-1)<<16)|(tim.v-1),0x100,0};
    s=Session{};s.stride=stride;s.native=native;s.t.hdmi=native;s.t.pcm=pcm;
    const XeRgb::Policy rgb=XeRgb::choose(native,mode,qs);s.qs=rgb.qs;
    s.t.qs=rgb.qs;s.t.range=unsigned(rgb.range);s.t.q=rgb.q;
    auto &t=s.t;t.surf=surf;
    auto &pllA=s.pllA,&mux=s.mux,&pw=s.pw,&clk=s.clk,&pipe=s.pipe,&port=s.port,&func=s.func,&aPipe=s.aPipe,&aPort=s.aPort,&old0=s.old0,&old1=s.old1;
    auto &cl5=s.cl5,&cl10=s.cl10,&dw5=s.dw5;
    auto &p=s.p,&d2=s.d2,&d4=s.d4,&d7=s.d7;
    auto &saved=s.saved;
    auto &oldCtl=s.oldCtl,&oldSurf=s.oldSurf;
    auto &oldPlane=s.oldPlane;
    auto &planeSetup=s.planeSetup,&planeActive=s.planeActive,&power=s.power,&pllCfg=s.pllCfg,&pll=s.pll,&routed=s.routed,&ddip=s.ddip,&transclk=s.transclk,&phy=s.phy,&timings=s.timings,&fun=s.fun,&active=s.active,&buffer=s.buffer;
    const uint32_t pa=io.read(0x7027c),ca=io.read(0x7017c);
    if(pa==~0u||ca==~0u||(pa&0xfff)!=1024||((pa>>16)&0xfff)+1!=(ca&0xfff)||
       ((ca>>16)&0xfff)>=2048 || ((ca>>16)&0xfff)<(ca&0xfff) ||
       io.read(0x701ac)!=surf || (surf&0xfff)|| stride!=0x78 ||
       !valid(io,0x70180,0xffffffffu,0x84000008u)||io.read(0x70190)!=0x0437077fu||
       io.read(0x701a4)!=0||io.read(0x70188)!=stride ||
       !valid(io,0x45008,STATE,STATE)||!valid(io,0x44fe8,STATE,STATE)||
       !(wm&EN)||(wm&0xfff)>992) return t;
    pllA=io.read(0x46010);mux=io.read(MUX);pw=io.read(W);clk=io.read(TCLK);
    pipe=io.read(PIPE);port=io.read(BUF);func=io.read(FUNC);aPipe=io.read(0x70008);aPort=io.read(0x64000);
    old0=io.read(XeHdmiPll::C0);old1=io.read(XeHdmiPll::C1);
    if(pllA!=0xcc000000||mux==~0u||(mux&0xc03)!=0x800||pw!=3||clk!=0||
       pipe==~0u||(pipe&(EN|STATE))||port!=IDLE||func==~0u||(func&EN)||
       aPipe==~0u||!(aPipe&EN)||aPort==~0u||!(aPort&EN)||old0==~0u||old1==~0u||
       io.read(XeHdmiPll::EN)!=0||!valid(io,0x51004,0xe0000000,0x40000000)||
       !valid(io,0x45404,0xff,0xff)||!valid(io,0x45504,~0u,0)||
       !valid(io,HPD,1u<<17,1u<<17)||!valid(io,0x64c04,1u<<23,0)||
       !valid(io,COMP,EN,EN)||!valid(io,0x61404,~0u,0)||
       !valid(io,0x61420,EN,0)||!valid(io,XePacket::CTL,XePacket::OTHER,0)||
       !valid(io,0x71080,0x3fu,0)||!valid(io,0x68980,EN,0)||!valid(io,0x68a80,EN,0))
        return t;
    for(unsigned i=0;i<7;++i)if(!valid(io,0x71180+0x100*i,EN,0))return t;
    cl5=io.read(CL5);cl10=io.read(CL10);dw5=io.read(tx(5,0));
    if(cl5==~0u||cl10==~0u||dw5==~0u)return t;
    for(unsigned i=0;i<4;++i){
        p[i]=io.read(pcs(i));d2[i]=io.read(tx(2,i));d4[i]=io.read(tx(4,i));d7[i]=io.read(tx(7,i));
        if(p[i]==~0u||d2[i]==~0u||d4[i]==~0u||d7[i]==~0u||io.read(tx(5,i))!=dw5)return t;
    }
    for(unsigned i=0;i<sizeof(regs)/sizeof(regs[0]);++i){saved[i]=io.read(regs[i]);if(saved[i]==~0u)return t;}
    uint32_t c0=0,c1=0;if(!config(c0,c1,mode))return t;
    oldCtl=io.read(PCTL);oldSurf=io.read(PSURF);
    if(oldCtl==~0u||oldSurf==~0u||(oldCtl&EN))return t;
    for(unsigned i=0;i<sizeof(planeRegs)/sizeof(planeRegs[0]);++i){oldPlane[i]=io.read(planeRegs[i]);if(oldPlane[i]==~0u)return t;}
    // No B buffer assignment is left behind by another client.
    if(oldPlane[5]!=0)return t;
    if(rgb.limited&&!s.output.capture(io)){t.status=PacketFailed;return t;}
    const uint32_t imageValues[]={stride,0,XeTiming::plane(tim),0,0x2000u,0x03df0000u,XeTiming::line(tim),
      wm,0,0,0,0,0,wm,0,0,oldPlane[16]&~0xc0000003u,XeRgb::modeWord(oldPlane[17],rgb.limited)};
    s.dirty=true;
    do {
        io.write(XeHdmiPll::EN,XeHdmiPll::PWR);power=true;t.phase=1;
        if(!poll(io,XeHdmiPll::EN,XeHdmiPll::PSTATE,XeHdmiPll::PSTATE)){t.status=PowerFailed;break;}
        io.write(XeHdmiPll::C0,c0);io.write(XeHdmiPll::C1,c1);pllCfg=true;
        if(io.read(XeHdmiPll::C0)!=c0||io.read(XeHdmiPll::C1)!=c1){t.status=PLLFailed;break;}
        io.write(XeHdmiPll::EN,XeHdmiPll::PWR|XeHdmiPll::PLL);pll=true;t.phase=2;
        if(!poll(io,XeHdmiPll::EN,XeHdmiPll::LOCK,XeHdmiPll::LOCK)){t.status=PLLFailed;break;}
        t.pll=io.read(XeHdmiPll::EN);
        // Select DPLL1 for B, then ungate B in a distinct write. A is untouched.
        io.write(MUX,(io.read(MUX)&~0xcu)|4u);(void)io.read(MUX);
        io.write(MUX,io.read(MUX)&~0x800u);routed=true;
        if(!valid(io,MUX,0xc0f,4)){t.status=PLLFailed;break;}
        io.write(W,io.read(W)|8u);ddip=true;t.phase=3;
        if(!poll(io,W,4,4)){t.status=DdiPowerFailed;break;}t.well=io.read(W);
        io.write(TCLK,0x20000000u);transclk=true;
        if(!valid(io,TCLK,0xf0000000u,0x20000000u)){t.status=DdiPowerFailed;break;}
        // Configure B only, using firmware VBT HDMI level 4: swing=6, scalar=0x7f,
        // cursor=0x37, post1=8, post2=0. Firmware compensation is retained.
        // Group write for TX training as in i915; other lane values remain individual.
        phy=true;t.phase=4;
        for(unsigned i=0;i<4;++i)io.write(pcs(i),p[i]&~(1u<<26));
        io.write(CL5,cl5|3u);
        io.write(TX5G,dw5&~EN);
        const uint32_t tx5=(dw5&~(EN|(3u<<29)|(7u<<18)|(7u<<3)))|(1u<<29)|(2u<<18)|(6u<<3);
        io.write(TX5G,tx5);
        for(unsigned i=0;i<4;++i) {
            io.write(tx(2,i),(d2[i]&~0xb8ffu)|0x3098u);
            io.write(tx(4,i),(d4[i]&~(EN|0x3ffffu))|(i?EN:0)|0x8037u);
            io.write(tx(7,i),(d7[i]&~0x7f000000u)|0x7f000000u);
        }
        io.write(TX5G,tx5|EN);
        io.write(CL10,cl10&~0xf0u);
        if(!valid(io,tx(5,0),EN,EN)||!valid(io,CL10,0xf0u,0)){t.status=PhyFailed;break;}
        timings=true;t.phase=5;
        for(unsigned i=0;i<sizeof(regs)/sizeof(regs[0]);++i){io.write(regs[i],timingsForMode[i]);(void)io.read(regs[i]);}
        // Output CSC matrix before enabling its mode bit or the pipe.
        if(rgb.limited&&!s.output.program(io)){t.status=PacketFailed;break;}
        // Allocate B only after A is committed to the other slice.
        for(unsigned i=0;i<sizeof(planeRegs)/sizeof(planeRegs[0]);++i){io.write(planeRegs[i],imageValues[i]);(void)io.read(planeRegs[i]);}
        planeSetup=true;
        t.csc=io.read(XeRgb::Mode);
        if(t.csc!=imageValues[17]){t.status=PacketFailed;break;}
        // HSW+ per-transcoder HDMI infoframes are installed while the function is disabled.
        if(native){
            s.oldDip=io.read(XePacket::CTL);s.oldGcp=io.read(XePacket::GCP);
            if(s.oldDip==~0u||(s.oldDip&XePacket::OTHER)||s.oldGcp==~0u){t.status=PacketFailed;break;}
            bool good=true;
            for(unsigned i=0;i<8;++i){s.oldAvi[i]=io.read(XePacket::AVI+4*i);if(s.oldAvi[i]==~0u)good=false;}
            if(!good){t.status=PacketFailed;break;}
            s.packets=true;
            uint32_t words[8];XePacket::avi(words,mode,rgb.qs,rgb.range);
            io.write(XePacket::CTL,s.oldDip&~XePacket::OWN);
            io.write(XePacket::GCP,0);  // 8 bpc has no deep colour/phase bits
            for(unsigned i=0;i<8;++i)io.write(XePacket::AVI+4*i,words[i]);
            for(unsigned i=0;i<8;++i)if(io.read(XePacket::AVI+4*i)!=words[i])good=false;
            if(!good||io.read(XePacket::GCP)!=0){t.status=PacketFailed;break;}
            io.write(XePacket::CTL,s.oldDip|XePacket::OWN);
            t.dip=io.read(XePacket::CTL);
            if((t.dip&XePacket::OTHER)!=XePacket::OWN){t.status=PacketFailed;break;}
        }
        // HDMI mode=0, DVI mode=1; DDI B and positive sync unchanged.
        io.write(FUNC,XeTiming::link(tim,native));fun=true;t.link=io.read(FUNC);
        if(t.link!=XeTiming::link(tim,native)){t.status=PacketFailed;break;}
        io.write(PIPE,pipe|EN);active=true;
        if(!poll(io,PIPE,STATE,STATE)){t.status=PipeFailed;break;}
        t.pipe=io.read(PIPE);
        io.write(BUF,EN);buffer=true;t.phase=6;
        if(!poll(io,BUF,IDLE,0)){t.status=BufferFailed;break;}t.port=io.read(BUF);
        t.line1=io.read(0x71000);io.delay();t.line2=io.read(0x71000);
        if(io.read(0x701ac)!=surf||io.read(0x70188)!=stride){t.status=PlaneFailed;break;}
        io.write(PCTL,0x84000008u);io.write(PSURF,surf);planeActive=true;t.phase=7;io.pause();
        if(!valid(io,PCTL,EN,EN)||!poll(io,PLIVE,0xfffff000u,surf)){t.status=PlaneFailed;break;}
        // Mode is latched by the active pipe. Verify only its owned bits
        // once here, not inside the periodic hotplug/flip health polling.
        t.csc=io.read(XeRgb::Mode);
        if(t.csc==~0u||(t.csc&(XeRgb::Enable|XeRgb::PipeEnable))!=(rgb.limited?XeRgb::Enable:0u)){
            t.status=PacketFailed;break;
        }
        if(native){
            const uint32_t aviQ=io.read(XePacket::AVI+4);
            if(aviQ==~0u||((aviQ>>26)&3u)!=rgb.q){t.status=PacketFailed;break;}
        }
        t.live=io.read(PLIVE);t.status=OK;t.phase=8;
        s.running=true;
        return t;
    } while(false);
    return finish(io,s);
}
template<class IO> Result health(IO &io,const Session &s,uint32_t bSurf=0xffffffffu,bool independentPrimary=false) {
    if(!s.running)return Refused;
    if(!valid(io,HPD,1u<<17,1u<<17))return Removed;
    if(io.read(FUNC)!=s.t.link||
       (s.native&&!valid(io,XePacket::CTL,XePacket::OTHER,XePacket::OWN)))return PacketFailed;
    if(((!independentPrimary||bSurf==0xffffffffu)&&(io.read(0x701ac)!=s.t.surf||io.read(0x70188)!=s.stride))||
       !valid(io,0x70008,STATE|EN,STATE|EN)||!valid(io,PIPE,STATE|EN,STATE|EN)||
       !valid(io,BUF,EN,EN)||!valid(io,PCTL,EN,EN)||
       !valid(io,PLIVE,0xfffff000u,bSurf==0xffffffffu?s.t.surf:bSurf))return PlaneFailed;
    return OK;
}
template<class IO> Trace finish(IO &io, Session &s) {
    auto &t=s.t;
    if(!s.dirty||s.failed)return t;
    s.running=false;
    // Mark failed unless the full cleanup reaches the verified end.
    s.failed=true;
    auto &pllA=s.pllA,&mux=s.mux,&pw=s.pw,&clk=s.clk,&pipe=s.pipe,&port=s.port,&func=s.func,&aPipe=s.aPipe,&aPort=s.aPort,&old0=s.old0,&old1=s.old1;
    auto &cl5=s.cl5,&cl10=s.cl10,&dw5=s.dw5;
    auto &p=s.p,&d2=s.d2,&d4=s.d4,&d7=s.d7;
    auto &saved=s.saved;
    auto &oldCtl=s.oldCtl,&oldSurf=s.oldSurf;
    auto &oldPlane=s.oldPlane;
    auto &planeSetup=s.planeSetup,&planeActive=s.planeActive,&power=s.power,&pllCfg=s.pllCfg,&pll=s.pll,&routed=s.routed,&ddip=s.ddip,&transclk=s.transclk,&phy=s.phy,&timings=s.timings,&fun=s.fun,&active=s.active,&buffer=s.buffer;
    const auto surf=t.surf;
    // Stop B scanout before shutting the pipe down or releasing A's slice2.
    if(planeActive){io.write(PCTL,oldCtl&~EN);io.write(PSURF,surf);io.pause();io.pause();
        if(!valid(io,PCTL,EN,0)){t.status=CleanupFailed;return t;}}
    // Shutdown in the documented order. Never gate a clock feeding an active pipe.
    if(active){io.write(PIPE,pipe&~EN);if(!poll(io,PIPE,STATE,0)){t.status=CleanupFailed;return t;}}
    if(fun)io.write(FUNC,func);
    if(buffer){io.write(BUF,0);if(!poll(io,BUF,IDLE,IDLE)){t.status=CleanupFailed;return t;}}
    if(s.packets){
        io.write(XePacket::CTL,s.oldDip&~XePacket::OWN);
        if(!valid(io,XePacket::CTL,XePacket::OWN,0)){t.status=CleanupFailed;return t;}
        for(unsigned i=0;i<8;++i)io.write(XePacket::AVI+4*i,s.oldAvi[i]);
        io.write(XePacket::GCP,s.oldGcp);io.write(XePacket::CTL,s.oldDip);
        bool ok=io.read(XePacket::CTL)==s.oldDip&&io.read(XePacket::GCP)==s.oldGcp;
        for(unsigned i=0;i<8;++i)if(io.read(XePacket::AVI+4*i)!=s.oldAvi[i])ok=false;
        if(!ok){t.status=CleanupFailed;return t;}
    }
    // B is now inactive. Restore the exact matrix before old CSC mode.
    if(!s.output.restore(io)){t.status=CleanupFailed;return t;}
    if(planeSetup){
        for(unsigned i=0;i<sizeof(planeRegs)/sizeof(planeRegs[0]);++i)io.write(planeRegs[i],oldPlane[i]);
        io.write(PCTL,oldCtl);io.write(PSURF,oldSurf);
    }
    if(timings)for(unsigned i=0;i<sizeof(regs)/sizeof(regs[0]);++i)io.write(regs[i],saved[i]);
    if(phy){
        io.write(TX5G,dw5&~EN);
        for(unsigned i=0;i<4;++i){io.write(pcs(i),p[i]);io.write(tx(2,i),d2[i]);io.write(tx(4,i),d4[i]);io.write(tx(7,i),d7[i]);}
        io.write(TX5G,dw5);io.write(CL10,cl10);io.write(CL5,cl5);
    }
    if(transclk)io.write(TCLK,clk);
    if(ddip){io.write(W,io.read(W)&~8u);if(!poll(io,W,4,0)){t.status=CleanupFailed;return t;}}
    if(routed){io.write(MUX,io.read(MUX)|0x800u);io.write(MUX,(io.read(MUX)&~0xcu)|(mux&0xcu));}
    if(pll){io.write(XeHdmiPll::EN,XeHdmiPll::PWR);if(!poll(io,XeHdmiPll::EN,XeHdmiPll::LOCK,0)){t.status=CleanupFailed;return t;}}
    if(pllCfg){io.write(XeHdmiPll::C0,old0);io.write(XeHdmiPll::C1,old1);}
    if(power){io.write(XeHdmiPll::EN,0);if(!poll(io,XeHdmiPll::EN,XeHdmiPll::PSTATE,0)){t.status=CleanupFailed;return t;}}
    t.post=(io.read(PIPE)&(EN|STATE))|(io.read(BUF)&EN)|io.read(XeHdmiPll::EN);
    if(t.post||(io.read(MUX)&0xc0fu)!=(mux&0xc0fu)||(io.read(W)&0xf)!=(pw&0xf)||io.read(TCLK)!=clk||
       io.read(0x46010)!=pllA||io.read(0x70008)!=aPipe||io.read(0x64000)!=aPort||
       io.read(XeHdmiPll::C0)!=old0||io.read(XeHdmiPll::C1)!=old1)t.status=CleanupFailed;
    if(io.read(FUNC)!=func||io.read(PIPE)!=pipe||io.read(BUF)!=port||
       io.read(PCTL)!=oldCtl||io.read(DDB)!=oldPlane[5])t.status=CleanupFailed;
    if(planeSetup)for(unsigned i=0;i<sizeof(planeRegs)/sizeof(planeRegs[0]);++i)if(io.read(planeRegs[i])!=oldPlane[i])t.status=CleanupFailed;
    if(timings) for(unsigned i=0;i<sizeof(regs)/sizeof(regs[0]);++i)if(io.read(regs[i])!=saved[i])t.status=CleanupFailed;
    if(phy) {
       if(io.read(CL5)!=cl5||io.read(CL10)!=cl10)t.status=CleanupFailed;
       for(unsigned i=0;i<4;++i) if(io.read(pcs(i))!=p[i]||io.read(tx(2,i))!=d2[i]||io.read(tx(4,i))!=d4[i]||io.read(tx(5,i))!=dw5||io.read(tx(7,i))!=d7[i])t.status=CleanupFailed;
    }
    if(t.status!=CleanupFailed){s.dirty=false;s.failed=false;}
    return t;
}
template<class IO> Trace run(IO &io,uint32_t surf,uint32_t stride,uint32_t wm) {
    Session s;auto t=begin(io,s,surf,stride,wm);
    if(!s.running)return t;
    for(unsigned i=0;i<200;++i){
        auto st=health(io,s);if(st!=OK){s.t.status=st;break;}io.pause();
    }
    return finish(io,s);
}
}
