// SPDX-License-Identifier: BSD-2-Clause AND MIT
// Origin: Linux v6.12 intel_vbt_defs.h, intel_bios.c, intel_gmbus_regs.h, intel_gmbus.c (MIT); independent local VBT parser, wire fields also verified in the earlier local WhateverXe/kern_vbt.hpp prototype.
// Reference attribution and retained notices: licenses/XeGfx-HDMI-references.txt.
// TGL DDI B HDMI DDC probe, no modesetting. Caller must validate board and serialize access.
#pragma once
#include <stdint.h>
#include <stddef.h>

namespace XeHDMI {
static inline uint32_t le(const uint8_t *p, unsigned n) {
    uint32_t x=0; for(unsigned i=0;i<n;++i) x|=uint32_t(p[i])<<(8*i); return x;
}
static inline bool eq(const uint8_t *p,const char *s,unsigned n) {
    for(unsigned i=0;i<n;++i) if(p[i]!=(uint8_t)s[i]) return false;
    return true;
}
// Unique native DDI B HDMI record, no USB-C/LSPCON/shared DDC.
// Fail closed rather than guessing a port for malformed firmware.
struct Route {
    unsigned pin=0,port=0,level=0;
    bool reversed=false;
    constexpr bool supportedDell() const {return pin==2&&(port==1||port==7)&&level==4&&!reversed;}
};
static inline Route vbtRoute(const uint8_t *v,size_t n) {
    if(!v || n<48 || !eq(v,"$VBT",4)) return {};
    const size_t h=le(v+22,2),sz=le(v+24,2),off=le(v+28,4);
    if(h<48 || sz<h || sz>n || off<h || off>sz || sz-off<22) return {};
    const uint8_t *b=v+off;
    if(!eq(b,"BIOS_DATA_BLOCK ",16)) return {};
    unsigned ver=le(b+16,2); size_t bh=le(b+18,2),bs=le(b+20,2);
    if(ver<216 || ver>256 || bh<22 || bs<bh || bs>sz-off) return {};
    for(size_t i=bh;i+3<=bs;) {
        size_t m=le(b+i+1,2); if(m>bs-i-3) return {};
        if(b[i]==2) {
            const uint8_t *p=b+i+3;
            if(m<5 || p[4]<38 || p[4]>64 || (m-5)%p[4]) return {};
            unsigned pin=0; const uint8_t *chosen=nullptr;
            for(size_t j=5;j<m;j+=p[4]) {
                const auto *c=p+j; unsigned t=le(c+2,2);
                if(!(t&2) || (c[16]!=1 && c[16]!=7)) continue; // HDMI-B or DP-B code
                // Require fixed TMDS only, as in the proven WEX parser.
                if((t&0x12)!=0x12 || (t&(4|0x1000|0x400|0x20|1)) ||
                   (c[23]&0x17) || (c[33]&3) || c[19]<1 || c[19]>3) return {};
                if(chosen) {
                    for(unsigned k=0;k<p[4];++k) if(chosen[k]!=c[k]) return {};
                } else { chosen=c; pin=c[19]; }
            }
            if(!pin) return {};
            // Reject another digital child claiming the same DDC wire.
            for(size_t j=5;j<m;j+=p[4]) {
                const auto *c=p+j; unsigned t=le(c+2,2);
                if((t&2) && c[19]==pin && c[16]!=1 && c[16]!=7) return {};
            }
            return {pin,chosen[16],unsigned(chosen[7]&31),bool(chosen[23]&2)};
        }
        // MIPI v3+ BDB block size is not the 16-bit size. Refuse unexpected
        // block before general definitions rather than walking past it.
        if(b[i]==53) return {};
        i+=3+m;
    }
    return {};
}
static inline unsigned vbtPin(const uint8_t *v,size_t n){return vbtRoute(v,n).pin;}
enum Result : unsigned { OK, NoHPD, Busy, BadPin, Nak, Timeout, InvalidEDID, Removed };
constexpr unsigned BlockBytes=128, MaxBlocks=4, MaxBytes=BlockBytes*MaxBlocks;
constexpr uint32_t HPD=0xc4000, HPDB=1u<<17;
constexpr uint32_t G0=0xc5100,G1=0xc5104,G2=0xc5108,G3=0xc510c,
                   G4=0xc5110,G5=0xc5120;
constexpr uint32_t VALID=1u<<30, CLEAR=1u<<31, INDEX=2u<<25,
                   WAIT=1u<<25, STOP=4u<<25;
constexpr uint32_t ACTIVE=1u<<9, NAK=1u<<10, READY=1u<<11,
                   STALL=1u<<13, WAITPHASE=1u<<14, INUSE=1u<<15;
static inline bool checkedBlock(const uint8_t *p,bool base) {
    if(base) {
        constexpr uint8_t hdr[]={0,255,255,255,255,255,255,0};
        for(unsigned i=0;i<8;++i) if(p[i]!=hdr[i]) return false;
    }
    uint8_t sum=0; for(unsigned i=0;i<128;++i) sum+=p[i]; return sum==0;
}
template<class IO> Result wait(IO &io,uint32_t bit,unsigned &budget) {
    for(;;) {
        uint32_t st=io.read(G2);
        if(st==~0u || (st&STALL)) return Timeout;
        if(st&NAK) return Nak;
        if(st&bit) return OK;
        if(budget==0) return Timeout;
        --budget; io.delay();
    }
}
template<class IO> bool idle(IO &io) {
    for(unsigned k=0;k<=20;++k) {
        uint32_t s=io.read(G2);
        if(s!=~0u && !(s&ACTIVE)) return true;
        if(k<20) io.delay();
    }
    return false;
}
// Caller serializes with framebuffer power transitions and admits exact board.
// Only take an already-idle, disabled GMBUS controller. Never use global
// interrupt registers, power wells, PLLs, pipe timings, planes, or AUX.
template<class IO> Result block(IO &io,unsigned pin,unsigned offset,uint8_t *p,unsigned segment=0) {
    if(!p || pin<1 || pin>3 || (offset!=0 && offset!=128) || segment>1) return BadPin;
    uint32_t h=io.read(HPD);
    if(h==~0u || !(h&HPDB)) return NoHPD;
    // GMBUS2 read can acquire the software semaphore. Check other state first.
    if(io.read(G0)!=0 || io.read(G4)!=0 || io.read(G5)!=0 ||
       (io.read(G1)&(CLEAR|VALID))) return Busy;
    uint32_t st=io.read(G2);
    if(st==~0u || (st&INUSE)) return Busy; // never clear another client's lock
    if(st&(ACTIVE|NAK|STALL|WAITPHASE)) {
        io.write(G2,INUSE); return Busy; // relinquish only our acquisition
    }
    io.write(G0,pin);  // 100 kHz; only the firmware-selected DDC pin
    unsigned budget=100;
    Result r=OK;
    // E-DDC segments 1 only, in the same owned transaction. 0x30
    // receives the segment pointer, not EDID data. No segment message
    // for base/first extension, for old DDC sinks. The indexed read
    // follows a WAIT/repeated START; only the final cycle sends STOP.
    if(segment){
        io.write(G3,segment);
        io.write(G1,VALID|WAIT|(1u<<16)|(0x30u<<1));
        r=wait(io,WAITPHASE,budget);
        if(r==OK){const uint32_t hp=io.read(HPD);if(hp==~0u||!(hp&HPDB))r=Removed;}
    }
    if(r==OK)io.write(G1,VALID|INDEX|WAIT|(128u<<16)|(offset<<8)|(0x50u<<1)|1u);
    for(unsigned i=0;r==OK&&i<128;i+=4) {
        r=wait(io,READY,budget);
        if(r!=OK) break;
        uint32_t v=io.read(G3);
        for(unsigned j=0;j<4;++j) p[i+j]=(uint8_t)(v>>(8*j));
    }
    if(r==OK) r=wait(io,WAITPHASE,budget);
    if(r==OK) {
        io.write(G1,VALID|STOP);
        if(!idle(io)) r=Timeout;
    } else if(r==Nak) {
        // Clear NAK only after the controller becomes idle (i915 sequence).
        if(idle(io)) { io.write(G1,CLEAR); io.write(G1,0); }
        else r=Timeout;
    } else {
        // A transaction that timed out must not be retried blindly.
        // STOP only if our transfer is active and the bus is not NAKed.
        uint32_t s=io.read(G2);
        if(s!=~0u && (s&ACTIVE) && !(s&NAK)) { io.write(G1,VALID|STOP); (void)idle(io); }
    }
    io.write(G0,0);
    const uint32_t finalState=io.read(G2);
    if(finalState==~0u || (finalState&ACTIVE)) return Timeout;
    io.write(G2,INUSE); // write-one-to-release, no read-modify-write
    if(r!=OK) return r;
    h=io.read(HPD);
    return h!=~0u && (h&HPDB) ? OK : Removed;
}
template<class IO> Result edid(IO &io,unsigned pin,uint8_t *p,unsigned &n,unsigned capacity=256) {
    n=0;
    if(!p||capacity<BlockBytes||capacity>MaxBytes||capacity%BlockBytes)return BadPin;
    Result r=block(io,pin,0,p);
    if(r!=OK) return r;
    if(!checkedBlock(p,true)) return InvalidEDID;
    const unsigned actual=unsigned(p[126])+1, limit=capacity/BlockBytes;
    const unsigned count=actual<limit?actual:limit;
    for(unsigned i=1;i<count;++i){
        r=block(io,pin,(i&1u)*BlockBytes,p+i*BlockBytes,i>>1);
        if(r!=OK)return r; // do not present a partially failed transaction
        if(!checkedBlock(p+i*BlockBytes,false))return InvalidEDID;
    }
    // Keep base extension count intact; only a checked contiguous prefix
    // is published, exactly as in the reviewed PR1 helper.
    n=count*BlockBytes;
    return OK;
}
}
