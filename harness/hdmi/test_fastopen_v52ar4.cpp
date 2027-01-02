// SPDX-License-Identifier: BSD-2-Clause
#include "../../shim/include/xg_hdmi_boot_poll.h"
#include <cassert>
#include <cstdio>
using namespace XgHdmiBootPoll;
int main(){
 for(unsigned h=0;h<4;++h)for(unsigned b=0;b<4;++b)assert(enabled(h,b)==(h==1&&b==1));
 for(unsigned t=0;t<20000;++t){
  assert(fast(1000,1000+t)==(t<15000));
  assert(fast(0xfffffff0u,0xfffffff0u+t)==(t<15000));
 }
 assert(FastSleepMs==2&&LegacySleepMs==100&&LegacyPollsUsed==150);
 std::puts("V52A-R4: 40000 time cases incl. wrap, opt-in only, 2 ms sleep/15 s bounded, original slow fallback.");
}
