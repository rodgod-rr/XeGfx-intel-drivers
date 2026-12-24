// SPDX-License-Identifier: BSD-2-Clause
#include "xefb_hdmi_clock_diag.h"
#include <cassert>
#include <map>
#include <cstdio>
using namespace XeClock;
struct Mock {
 std::map<uint32_t,uint32_t> regs{{0x46010,0xcc000000},{0x164280,0x01e17800},{0x70008,0xc0000024},{0x71008,0x24},{0x64000,0x80000003},{0x64100,0x80},{0x51004,0x40000021},{0x45404,0xff},{0xc4000,0x30000},{EN,0},{C0,0x018001d4},{C1,0x2644}};
 bool failPower=false,failLock=false,failUnlock=false;
 unsigned writes=0,delays=0;
 uint32_t read(uint32_t r){return regs.at(r);}
 void write(uint32_t r,uint32_t v){assert(r==EN||r==C0||r==C1);++writes;if(r==EN){const auto was=regs[r];regs[r]=v|(v&PWR&&!failPower?PSTATE:0)|(v&PLL&&!failLock?LOCK:0)|((was&LOCK)&&failUnlock?LOCK:0);}else regs[r]=v;}
 void delay(){++delays;}
};
int main(){
 Mock m;auto old=m.regs;auto t=run(m,85500);assert(t.status==OK&&t.locked==0xcc000000&&m.regs==old&&m.writes==8);
 Mock p;p.failPower=true;auto op=p.regs;assert(run(p,85500).status==PowerTimeout&&p.regs==op);
 Mock l;l.failLock=true;auto ol=l.regs;assert(run(l,85500).status==LockTimeout&&l.regs==ol);
 Mock busy;busy.regs[EN]=PWR;assert(run(busy,85500).status==Refused&&busy.writes==0);
 Mock route;route.regs[0x164280]&=~0x800u;assert(run(route,85500).status==Refused&&route.writes==0);
 Mock no;no.regs[0xc4000]=0x10000;assert(run(no,85500).status==Refused&&no.writes==0);
 Mock bad;assert(run(bad,148500).status==Refused&&bad.writes==0);
 Mock stuck;stuck.failUnlock=true;assert(run(stuck,85500).status==CleanupFailed&&(stuck.regs[EN]&LOCK));
 puts("HDMI clock: 85.5 MHz, lock, restore, timeouts, busy PLL and write scope passed.");
}
