// SPDX-License-Identifier: BSD-2-Clause AND MIT
// Origin: Linux v6.12 intel_dpll_mgr.c and i915_reg.h (MIT); TGL DPLL1 probe, no routing.
// Reference attribution and retained notices: licenses/XeGfx-HDMI-references.txt.
// Isolated TGL HDMI clock-only probe. No DDI clock selection or modeset.
// Register fields and sequencing: Linux v6.12 intel_dpll_mgr.c, i915_reg.h.
#pragma once
#include <stdint.h>
namespace XeClock {
constexpr uint32_t EN=0x46014, C0=0x16428c, C1=0x164290;
constexpr uint32_t PWR=1u<<27, PSTATE=1u<<26, PLL=1u<<31, LOCK=1u<<30;
enum Result { OK, Refused, PowerTimeout, LockTimeout, CleanupFailed };
struct Trace { uint32_t status=Refused, saved0=0,saved1=0,cfg0=0,cfg1=0,powered=0,locked=0,final=0; };
static inline bool config(unsigned khz,uint32_t &c0,uint32_t &c1) {
    // The only admitted mode in this diagnostic is the Samsung base DTD:
    // 85.5 MHz 8 bpc -> DCO 8.9775 GHz, divider 21 (P=7,Q=1,K=3).
    // TGL 38.4 MHz crystal divides to 19.2 MHz; WA 22010492432 halves fraction.
    if(khz!=85500)return false;
    uint64_t fixed=(uint64_t(khz)*5*21<<15)/19200;
    c0=uint32_t(fixed>>15)|uint32_t(((fixed&0x7fff)+1)/2)<<10;
    c1=(1u<<10)|(4u<<6)|(8u<<2);
    return c0==0x009401d3 && c1==0x520;
}
template<class IO> bool poll(IO&io,uint32_t mask,uint32_t wanted) {
    for(unsigned i=0;i<=10;++i) {
        uint32_t v=io.read(EN);
        if(v==~0u)return false;
        if((v&mask)==wanted)return true;
        if(i<10)io.delay();
    }
    return false;
}
// Assumes serialized with the framebuffer power lock. All writes are to DPLL1;
// never route its clock to any PHY. Never release an already-owned PLL.
template<class IO> Trace run(IO &io,unsigned khz) {
    Trace t;
    if(!config(khz,t.cfg0,t.cfg1))return t;
    const uint32_t a=io.read(0x46010), mux=io.read(0x164280),
        pipeA=io.read(0x70008),pipeB=io.read(0x71008),
        ddiA=io.read(0x64000),ddiB=io.read(0x64100),
        ref=io.read(0x51004),wells=io.read(0x45404),hpd=io.read(0xc4000);
    if(a==~0u||mux==~0u||pipeA==~0u||pipeB==~0u||ddiA==~0u||ddiB==~0u||
       ref==~0u||wells==~0u||hpd==~0u||
       (a&(PWR|PSTATE|PLL|LOCK))!=(PWR|PSTATE|PLL|LOCK)||
       (mux&0xc03)!=0x800 || !(pipeA&(1u<<31)) || (pipeB&0xc0000000u) ||
       !(ddiA&(1u<<31)) || (ddiB&(1u<<31)) ||
       (ref&0xe0000000u)!=0x40000000u || (wells&3)!=3 || !(hpd&(1u<<17)) ||
       io.read(EN)!=0)return t;
    t.saved0=io.read(C0);t.saved1=io.read(C1);
    if(t.saved0==~0u||t.saved1==~0u)return t;
    io.write(EN,PWR);
    bool power=poll(io,PSTATE,PSTATE);
    t.powered=io.read(EN);
    bool configWritten=false,enabled=false;
    t.status=PowerTimeout;
    if(power) {
        io.write(C0,t.cfg0);io.write(C1,t.cfg1);configWritten=true;
        if(io.read(C0)==t.cfg0&&io.read(C1)==t.cfg1) {
            io.write(EN,PWR|PLL);enabled=true;
            t.status=poll(io,LOCK,LOCK)?OK:LockTimeout;
            t.locked=io.read(EN);
        } else t.status=LockTimeout;
    }
    if(enabled) {
        io.write(EN,PWR);
        if(!poll(io,LOCK,0)){t.status=CleanupFailed;t.final=io.read(EN);return t;}
    }
    if(configWritten) {
        io.write(C0,t.saved0);io.write(C1,t.saved1);
        if(io.read(C0)!=t.saved0||io.read(C1)!=t.saved1)t.status=CleanupFailed;
    }
    io.write(EN,0);
    if(!poll(io,PSTATE,0))t.status=CleanupFailed;
    t.final=io.read(EN);
    if(t.final!=0 || io.read(0x46010)!=a || io.read(0x164280)!=mux ||
       io.read(0x70008)!=pipeA || io.read(0x71008)!=pipeB ||
       io.read(0x64000)!=ddiA || io.read(0x64100)!=ddiB)t.status=CleanupFailed;
    return t;
}
}
