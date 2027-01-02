// SPDX-License-Identifier: BSD-2-Clause
#include "xefb_hdmi_drain.h"
#include <cassert>
#include <cstdio>
using namespace XeHdmiDrain;
int main(){
 unsigned n=0;
 const uint64_t times[]={0,NotifyDelayNs-1,NotifyDelayNs,VblTailNs-1,VblTailNs,UINT64_MAX};
 for(unsigned mask=0;mask<64;++mask)for(auto t:times){
  bool on=mask&1,physical=mask&2,last=mask&4,stopping=mask&8,enabled=mask&16,cb=mask&32;
  assert(delayNotify(on,physical,last,t)==(!on&&physical&&last&&t<NotifyDelayNs));
  assert(vbl(on,physical,stopping,enabled,cb,t)==(!stopping&&enabled&&cb&&(on||(physical&&t<VblTailNs))));
  ++n;
 }
 for(unsigned h=0;h<8;++h){assert(drop(h,true)==(h==3));assert(!drop(h,false));}
 std::printf("V52A-R5: %u VBL/notification gate cases, exact head3 physical offline retirement, no forced interrupts.\n",n);
}
