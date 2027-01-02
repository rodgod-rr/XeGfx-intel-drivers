// SPDX-License-Identifier: BSD-2-Clause
#include "xefb_hdmi_pipeboot.h"
#include <cassert>
#include <cstdio>
using namespace XeHdmiPipeBoot;
int main(){
 unsigned n=0;
 for(unsigned m=0;m<128;++m)for(unsigned p=0;p<32;++p){
  bool opt=m&1,bound=m&2,capture=m&4,stage=m&8,closing=m&16,armed=m&32,scanout=m&64;
  assert(eligible(opt,bound,capture,stage,closing,armed,scanout,p)==(opt&&bound&&capture&&stage&&!closing&&armed&&scanout&&(p&24)==24));++n;
 }
 for(unsigned a=0;a<3;++a)for(unsigned d=0;d<3;++d)for(unsigned nest=0;nest<3;++nest)for(unsigned count=0;count<3;++count)for(unsigned t=0;t<2;++t){
  auto want=!t||count!=1||a>1?Refused:d||nest?Deferred:a?AlreadyActive:Running;
  assert(decide(a,d,nest,count,t)==want);++n;
 }
 assert(result(1,0)==Activated&&result(0,0)==StillInactive&&result(1,1)==Deferred&&result(3,0)==Refused);
 std::printf("V52A-R3: %u gate cases, exact single pipe, refuse deferred/foreign, bounded one-shot mode receipt.\n",n);
}
