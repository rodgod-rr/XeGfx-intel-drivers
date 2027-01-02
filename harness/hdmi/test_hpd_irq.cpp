#include "xefb_hdmi_hpd_irq.h"
#include <cassert>
#include <map>
#include <vector>
#include <utility>
#include <iostream>
using namespace XeHdmiHpdIrq;
struct Mock {
    std::map<uint32_t,uint32_t> reg{{ISR,0x10000},{IMR,0x3c853f07},{IER,0x03020000},{IIR,0}};
    std::vector<std::pair<uint32_t,uint32_t>> writes;
    unsigned sticky=0;
    bool maskFail=false;
    uint32_t read(uint32_t a){return reg.at(a);}
    void write(uint32_t a,uint32_t v){
        writes.emplace_back(a,v);
        if(a==IMR){if(!maskFail)reg[a]=v;}
        else if(a==IIR){assert(v==HPDB);if(sticky)--sticky;else reg[a]&=~v;}
        else assert(false);
    }
};
int main(){
    Mock m; const auto r=protect(m);
    assert(r.result==Protected&&r.changed&&r.acks==0&&r.maskAfter==0x3c873f07);
    assert(m.reg[IER]==0x03020000&&m.reg[ISR]==0x10000);
    assert(m.writes.size()==1&&m.writes[0].first==IMR);
    m.reg[ISR]|=HPDB; m.reg[IIR]=HPDB|0x800000;
    auto r2=protect(m);
    assert(r2.result==Protected&&!r2.changed&&r2.acks==1);
    assert(m.reg[ISR]==0x30000&&m.reg[IIR]==0x800000&&m.writes.size()==2);
    assert(m.writes[1]==std::make_pair(IIR,HPDB));
    m.reg[ISR]&=~HPDB; r2=protect(m);assert(r2.result==Protected&&m.writes.size()==2);
    Mock m2;m2.reg[IIR]=HPDB;m2.sticky=1;
    assert(protect(m2).acks==2&&m2.reg[IIR]==0);
    Mock m3;m3.reg[IIR]=HPDB;m3.sticky=3;
    assert(protect(m3).result==AckFailed&&m3.writes.size()==3);
    Mock m4;m4.maskFail=true;m4.reg[IIR]=HPDB;
    assert(protect(m4).result==MaskFailed&&m4.writes.size()==1);
    Mock m5;m5.reg[ISR]=~0u;assert(protect(m5).result==Invalid&&m5.writes.empty());
    Mock m6;m6.reg[IER]=~0u;assert(protect(m6).result==Invalid&&m6.writes.empty());
    Mock m7;m7.reg[IIR]=~0u;assert(protect(m7).result==Invalid&&m7.writes.empty());
    Mock m8;m8.reg[IMR]=~0u;assert(protect(m8).result==Protected&&m8.writes.empty());
    std::cout<<"V50A: exact Dell mask, W1C isolated, unrelated sources and live HPD preserved, idempotence, bounded double clear, invalid/readback refusal passed.\n";
}
