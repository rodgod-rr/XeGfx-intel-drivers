// SPDX-License-Identifier: BSD-2-Clause
#include "xefb_hdmi_boot.h"
#include <cassert>
#include <cstdio>
#include <initializer_list>
int main(){
 using namespace XeHdmiBoot;
 unsigned count=0;
 for(unsigned mask=0;mask<128;++mask){
    bool opt=mask&1,stopping=mask&2,idle=mask&4,resident=mask&8,hardware=mask&16,edid=mask&32;
    unsigned step=mask&64?1:0;
    for(unsigned polls: {0u,159u,160u,161u}){
       const auto got=decide(opt,stopping,idle,step,resident,hardware,edid,polls);
       const auto expected=(!opt||stopping||!idle||step||polls>=MaxPolls)?Stop:
           (!resident||!hardware||!edid?Wait:Prepare);
       assert(got==expected);++count;
    }
 }
 assert(decide(true,false,true,0,true,true,false,0)==Wait);
 assert(decide(true,false,true,0,true,true,true,0)==Prepare);
 assert(decide(true,false,true,100,true,true,true,0)==Stop);
 std::printf("V52A: %u admission combinations; no sink, explicit opt-in, terminal receipt and bounded polling passed.\n",count);
}
