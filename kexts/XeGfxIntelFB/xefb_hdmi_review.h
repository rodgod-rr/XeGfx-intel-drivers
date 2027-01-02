// SPDX-License-Identifier: BSD-2-Clause
// Original HDMI review policy: portable decisions for the IOKit adapter.
#pragma once
#include <stdint.h>
namespace XeHdmiReview {
enum Retire { NoRetire, Detach, Terminate };
inline Retire retire(bool attached,bool started,bool inactive) {
    return !attached||inactive?NoRetire:started?Terminate:Detach;
}
inline bool pmExplicitOff(bool present,unsigned value) {return present&&value==0;}
inline bool startupModeAllowed(unsigned depth,bool valid) {return depth==0&&valid;}
enum PmWake { RefuseWake, ImmediateWake, PendingWake };
inline PmWake pmWake(int32_t result,int32_t implied) {
    return result==implied?ImmediateWake:result>0?PendingWake:RefuseWake;
}
// A positive PM return is a promise of a future acknowledgement, not
// proof that IOKit already completed the transition.
inline bool pmComplete(bool pending,uint64_t requested,uint64_t current) {
    return pending&&requested==2&&current==2;
}
enum WsAction { IgnoreWs, SleepWs, WakeWs };
inline WsAction wsAction(uint32_t raw) {
    const unsigned state=raw&0xfu;
    return state==4?SleepWs:(state==0||state==1)?WakeWs:IgnoreWs;
}
inline bool wsComplete(WsAction action,int32_t result,int32_t unsupported) {
    return action==WakeWs&&(result==0||result==unsupported);
}
inline bool retryPrepare(unsigned step,bool idle,bool untouched,bool stopping,bool transitioning) {
    return (step==0||step==101)&&idle&&untouched&&!stopping&&!transitioning;
}
// PIPESTAT is W1C. Never replay other status bits; distinguish a stale
// underrun from one that occurs during/after the new DDB transaction.
template<class IO> bool clearUnderrun(IO &io,uint32_t reg) {
    constexpr uint32_t bit=1u<<31;
    const uint32_t before=io.read(reg);
    if(before==~0u)return false;
    if(!(before&bit))return true;
    io.write(reg,bit);
    const uint32_t after=io.read(reg);
    return after!=~0u&&!(after&bit);
}
}
