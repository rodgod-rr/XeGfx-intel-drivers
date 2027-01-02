// SPDX-License-Identifier: BSD-2-Clause
#include "xefb_hdmi_profile.h"
#include <cassert>
#include <cstdio>
using namespace XeHdmiProfile;
int main(){
 unsigned n=0;
 const uint64_t times[]={0,InitialWsGraceNs-1,InitialWsGraceNs,UINT64_MAX};
 for(unsigned m=0;m<64;++m)for(unsigned p=0;p<=Blocked;++p)for(auto t:times){
  const bool boot=m&1,sleep=m&2,pub=m&4,clean=m&8,awake=m&16,ever=m&32;
  assert(preserveInitialWsSleep(boot,sleep,(Phase)p,pub,clean,awake,ever,t)==
         (boot&&sleep&&p==Prepared&&pub&&clean&&awake&&!ever&&t<InitialWsGraceNs));
  ++n;
 }
 State s;assert(s.begin()&&s.prepared());
 assert(preserveInitialWsSleep(true,true,s.phase,true,true,true,false,100));
 assert(s.phase==Prepared);assert(s.activate());
 assert(!preserveInitialWsSleep(true,true,s.phase,true,true,true,true,100));
 std::printf("V52A-R6: %u gate cases, only pre-first-act boot WSAA sleep grace, PM/hibernate and active unchanged.\n",n);
}
