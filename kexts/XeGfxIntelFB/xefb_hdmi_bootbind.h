// SPDX-License-Identifier: BSD-2-Clause
// Local boot coordination; no new display-pipe or register protocol.
#pragma once
namespace XeHdmiBootBind {
enum Receipt : unsigned { Off, Deferred, Prepared, Bound, Refused, FinishRefused };
inline bool eligible(bool opt,bool native,bool regLock,bool outsideGate,bool armed,unsigned level,bool prepared){
    return opt&&native&&regLock&&outsideGate&&!armed&&level>=3&&prepared;
}
inline bool canDefer(bool requested,bool armed,bool scanout,unsigned piped,bool changed){
    return requested&&!armed&&scanout&&(piped&(1u<<4))&&changed;
}
inline bool commandAllowed(bool normalArmed,bool internalBoot,bool token,bool scanout,unsigned piped,unsigned command){
    const bool early=internalBoot&&token&&(command==1||command==2);
    return (normalArmed||early)&&scanout&&(piped&(1u<<4));
}
}
