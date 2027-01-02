// SPDX-License-Identifier: BSD-2-Clause
#include "xefb_hdmi_bootbind.h"
#include <cassert>
#include <cstdio>
#include <initializer_list>
int main(){
 using namespace XeHdmiBootBind;
 unsigned n=0;
 for(unsigned mask=0;mask<128;++mask){
    const bool opt=mask&1,native=mask&2,lock=mask&4,out=mask&8,armed=mask&16,prepared=mask&32,change=mask&64;
    for(unsigned level:{0u,1u,2u,3u,4u}){
        assert(eligible(opt,native,lock,out,armed,level,prepared)==(opt&&native&&lock&&out&&!armed&&level>=3&&prepared));
        ++n;
    }
    for(unsigned piped:{0u,8u,16u,24u}) {
        assert(canDefer(opt,armed,native,piped,change)==(opt&&!armed&&native&&(piped&16)&&change));
        for(unsigned cmd:{0u,1u,2u,3u,4u}){
            const bool allow=(armed||(opt&&lock&&(cmd==1||cmd==2)))&&native&&(piped&16);
            assert(commandAllowed(armed,opt,lock,native,piped,cmd)==allow);++n;
        }
        ++n;
    }
 }
 assert(!commandAllowed(false,true,true,true,16,3)); // no boot activation
 assert(!commandAllowed(false,false,true,true,16,1)); // no sysctl privilege
 assert(commandAllowed(false,true,true,true,16,2));
 std::printf("V52A-R1: %u early bind gate combinations, preserved primary order and no early activation.\n",n);
}
