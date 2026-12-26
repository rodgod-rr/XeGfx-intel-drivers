// SPDX-License-Identifier: BSD-2-Clause
#include "xefb_hdmi_profile.h"
#include <cassert>
#include <vector>
#include <iostream>
using namespace XeHdmiProfile;
std::vector<uint8_t> vbt(){
    std::vector<uint8_t> a(48+22+3+5+40);
    a[0]='$';a[1]='V';a[2]='B';a[3]='T';a[22]=48;a[24]=uint8_t(a.size());a[28]=48;
    auto *b=a.data()+48;const char name[]="BIOS_DATA_BLOCK ";
    for(unsigned i=0;i<16;++i)b[i]=name[i];
    b[16]=230;b[18]=22;b[20]=70;b[22]=2;b[23]=45;b[29]=40;
    auto *c=b+30;c[2]=0x12;c[7]=4;c[16]=1;c[19]=2;
    return a;
}
int main(){
    assert(dellBoard(0x9a49,3,0x0b241028));
    assert(!dellBoard(0x9a49,3,0x0b251028));
    assert(!requested(0,1,true,false,true));
    assert(!requested(1,0,true,false,true));
    assert(!requested(1,1,false,false,true));
    assert(!requested(1,1,true,true,true));
    assert(!requested(1,1,true,false,false));
    assert(requested(1,1,true,false,true));
    auto b=vbt();auto r=XeHDMI::vbtRoute(b.data(),b.size());
    assert(r.pin==2&&r.port==1&&r.level==4&&!r.reversed);
    assert(admitted(true,true,r)&&!admitted(false,true,r)&&!admitted(true,false,r));
    b[48+30+7]=3;r=XeHDMI::vbtRoute(b.data(),b.size());assert(!admitted(true,true,r));
    b=vbt();b[48+30+23]=2;assert(!admitted(true,true,XeHDMI::vbtRoute(b.data(),b.size())));
    b=vbt();b[48+30+16]=7;assert(admitted(true,true,XeHDMI::vbtRoute(b.data(),b.size())));
    b=vbt();b[48+30+19]=1;assert(!admitted(true,true,XeHDMI::vbtRoute(b.data(),b.size())));
    State s;assert(!s.activate()&&s.begin()&&!s.activate()&&s.prepared()&&s.activate());
    s.powerDown(true);assert(s.phase==Down&&!s.begin()&&!s.activate());
    State t;assert(t.begin());t.powerDown(false);assert(t.phase==Blocked&&!t.prepared());
    std::cout<<"PR2 profile: default off, exact board+VBT level/pin/port, no mux, native core, noflip, one-shot and failure closure passed.\n";
}
