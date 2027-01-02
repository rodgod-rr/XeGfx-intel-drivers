// SPDX-License-Identifier: BSD-2-Clause
#pragma once
namespace XeHdmiPipeBoot {
enum Receipt : unsigned { NotRun, AlreadyActive, Activated, StillInactive, Refused, Deferred, Running };
inline bool eligible(bool opt,bool bound,bool capture,bool activeStage,bool closing,bool armed,bool scanout,unsigned piped){
    return opt&&bound&&capture&&activeStage&&!closing&&armed&&scanout&&(piped&24u)==24u;
}
inline Receipt decide(unsigned active,unsigned defer,unsigned nest,unsigned matches,bool target){
    if(!target||matches!=1||active>1)return Refused;
    if(defer||nest)return Deferred;
    return active?AlreadyActive:Running;
}
inline Receipt result(unsigned active,unsigned defer){
    if(active>1)return Refused;
    if(defer)return Deferred;
    return active?Activated:StillInactive;
}
}
