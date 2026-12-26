// SPDX-License-Identifier: BSD-2-Clause
#pragma once
#include <stdint.h>

namespace XeHdmiHpdIrq {
// TGL/ICP-compatible south display engine, DDI B. See Linux v6.8
// i915_reg.h: SDE_DDI_HOTPLUG_ICP(HPD_PORT_B), SDEISR/IMR/IIR/IER.
// SDEISR exposes live HPD independently of the interrupt mask. The Dell
// native framebuffer polls that live bit; it never consumes the HPD IRQ.
constexpr uint32_t ISR=0xc4000, IMR=0xc4004, IIR=0xc4008, IER=0xc400c;
constexpr uint32_t HPDB=1u<<17;
enum Result : unsigned { Invalid=0, Protected=1, MaskFailed=2, AckFailed=3 };
struct Receipt {
    Result result=Invalid;
    uint32_t liveBefore=0,liveAfter=0,maskBefore=0,maskAfter=0,
             enabled=0,pendingBefore=0,pendingAfter=0;
    unsigned acks=0;
    bool changed=false;
};
template<class IO> Receipt protect(IO &io) {
    Receipt r;
    r.liveBefore=io.read(ISR);
    r.maskBefore=io.read(IMR);
    r.enabled=io.read(IER);
    r.pendingBefore=io.read(IIR);
    // IMR=all ones is a valid all-masked configuration. The other
    // all-ones values indicate an inaccessible/invalid register bank.
    if(r.liveBefore==~0u||r.enabled==~0u||r.pendingBefore==~0u)return r;
    const uint32_t expected=r.maskBefore|HPDB;
    if(expected!=r.maskBefore){
        io.write(IMR,expected);
        r.changed=true;
    }
    r.maskAfter=io.read(IMR); // posting read, verify all unrelated bits
    if(r.maskAfter!=expected){r.result=MaskFailed;return r;}
    // Clear only the DDI-B W1C bit, and only when observed pending.
    // A double-buffered interrupt identity may require two clears.
    r.pendingAfter=io.read(IIR);
    while(r.pendingAfter!=~0u&&(r.pendingAfter&HPDB)&&r.acks<2){
        io.write(IIR,HPDB);
        ++r.acks;
        r.pendingAfter=io.read(IIR);
    }
    r.liveAfter=io.read(ISR);
    if(r.pendingAfter==~0u||r.liveAfter==~0u){r.result=Invalid;return r;}
    if(r.pendingAfter&HPDB){r.result=AckFailed;return r;}
    // The mask is deliberately maintained during unplug/polling, not
    // restored to the unsafe unmasked firmware setting.
    r.result=Protected;
    return r;
}
}
