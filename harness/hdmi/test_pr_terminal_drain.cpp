#include "xefb_hdmi_drain.h"
#include <cassert>
#include <cstdio>
using namespace XeHdmiDrain;
int main(){
 for(unsigned b=0;b<128;b++){
  bool want=b&1,physical=b&2,active=b&4,registered=b&8,admitted=b&16,on=b&32,stopping=b&64;
  assert(terminalEligible(want,physical,active,registered,admitted,on,stopping)==(want&&!physical&&active&&registered&&admitted&&on&&!stopping));
 }
 for(unsigned i=0;i<256;i++)assert(drop(i,true)==(i==3));
 assert(!drop(3,false));
 assert(vbl(false,true,false,true,true,VblTailNs-1));
 assert(!vbl(false,true,false,true,true,VblTailNs));
 assert(!vbl(false,true,false,false,true,0));
 assert(!vbl(false,true,true,true,true,0));
 assert(delayNotify(false,true,true,NotifyDelayNs-1));
 assert(!delayNotify(false,true,true,NotifyDelayNs));
 puts("Terminal drain gates: 128 combinations; exact head3 only, bounded enabled VBL, bounded notification delay.");
}
