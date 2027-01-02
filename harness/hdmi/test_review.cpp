// SPDX-License-Identifier: BSD-2-Clause
#include "xefb_hdmi_review.h"
#include <cassert>
#include <iostream>
#include <vector>
#include <utility>
using namespace XeHdmiReview;
struct FakeIO {
    uint32_t status=0;
    bool stubborn=false;
    std::vector<std::pair<uint32_t,uint32_t>> writes;
    uint32_t read(uint32_t r) {assert(r==0x70058);return status;}
    void write(uint32_t r,uint32_t v) {assert(r==0x70058);writes.emplace_back(r,v);if(!stubborn)status&=~v;}
};
int main(){
    unsigned cases=0;
    for(bool a:{false,true})for(bool s:{false,true})for(bool i:{false,true}){
        auto got=retire(a,s,i);
        assert(got==(!a||i?NoRetire:s?Terminate:Detach));++cases;
    }
    for(bool present:{false,true})for(unsigned value:{0u,1u,2u,~0u}){
        assert(pmExplicitOff(present,value)==(present&&value==0));++cases;
    }
    for(unsigned depth:{0u,1u,2u,~0u})for(bool valid:{false,true}){
        assert(startupModeAllowed(depth,valid)==(depth==0&&valid));++cases;
    }
    constexpr int32_t unsupported=static_cast<int32_t>(0xe00002c7u);
    assert(!pmComplete(true,0x100000002ull,2)); assert(!pmComplete(true,2,0x100000002ull)); cases+=2;
    assert(pmWake(0,0)==ImmediateWake);assert(pmWake(45000000,0)==PendingWake);
    assert(pmWake(unsupported,0)==RefuseWake);cases+=3;
    for(bool pending:{false,true})for(unsigned req=0;req<4;++req)for(unsigned actual=0;actual<4;++actual){
        assert(pmComplete(pending,req,actual)==(pending&&req==2&&actual==2));++cases;
    }
    for(unsigned state=0;state<16;++state)for(uint32_t flags:{0u,0x10u,0x80000010u}){
        const auto expected=state==4?SleepWs:state==0||state==1?WakeWs:IgnoreWs;
        assert(wsAction(state|flags)==expected);
        assert(wsComplete(expected,0,unsupported)==(expected==WakeWs));
        assert(wsComplete(expected,unsupported,unsupported)==(expected==WakeWs));
        assert(!wsComplete(expected,static_cast<int32_t>(0xe00002d8u),unsupported));
        cases+=4;
    }
    assert(wsAction(0x80000013u)==IgnoreWs&&wsAction(0x11u)==WakeWs&&wsAction(5)==IgnoreWs);
    for(unsigned step:{0u,1u,11u,60u,100u,101u})
      for(bool idle:{false,true})for(bool untouched:{false,true})for(bool stopping:{false,true})for(bool transitioning:{false,true}){
        assert(retryPrepare(step,idle,untouched,stopping,transitioning)==
          ((step==0||step==101)&&idle&&untouched&&!stopping&&!transitioning));++cases;
      }
    FakeIO io;io.status=0x00100003;assert(clearUnderrun(io,0x70058)&&io.writes.empty());
    io.status=0x80100003;assert(clearUnderrun(io,0x70058)&&io.status==0x00100003);
    assert(io.writes.size()==1&&io.writes[0].second==0x80000000);
    io.status=0x80000000;io.stubborn=true;assert(!clearUnderrun(io,0x70058));
    io.status=~0u;const auto n=io.writes.size();assert(!clearUnderrun(io,0x70058)&&io.writes.size()==n);
    cases+=5;
    std::cout<<"HDMI review: "<<cases<<" behavioral cases; cancellation, PM ack, WSAA values, retry, explicit PM and W1C passed.\n";
}
