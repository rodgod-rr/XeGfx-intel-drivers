#include "xefb_hdmi_power_guard.h"
#include <cassert>
#include <iostream>
using namespace XeHdmiPower;
int main(){
    for(uint32_t requested=0;requested<0x40000;++requested){
        assert(decide(true,false,0,requested)==(requested?Refuse:Noop));
        assert(decide(false,true,0,requested)==(requested?Refuse:Noop));
        assert(decide(true,true,0,requested)==(requested?Refuse:Noop));
        assert(decide(false,false,0,requested)==Original);
        assert(decide(false,false,1,requested)==Original);
        assert(decide(true,false,1,requested)==Refuse);
        assert(decide(false,true,1,requested)==Refuse);
    }
    assert(decide(true,false,0,0xffffffff)==Refuse);
    assert(hardwareSafe(0,0x00100001,0));
    assert(!hardwareSafe(1,0,0));
    assert(!hardwareSafe(0,0x80000000,0));
    assert(!hardwareSafe(0,0,0x80000000));
    assert(!hardwareSafe(0,0,0xffffffff));
    std::cout<<"V50B: native reservation, uncertain ownership, zero no-op, nonzero refusal, legacy unchanged, preexisting nonzero and inherited PSR/DC refusal passed.\n";
}
