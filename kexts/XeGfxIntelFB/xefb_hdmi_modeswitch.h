// SPDX-License-Identifier: BSD-2-Clause
// Origin: original XeGfx HDMI contribution, BSD-2-Clause; V51B was the contributor’s earlier Dell-specific HDMI experiment, not an upstream version.
#pragma once
#include "xefb_hdmi_pipe.h"
// Only B is restored/reprogrammed. Caller keeps A's DDB allocation, flip hold,
// the independent pinned surface, and serialization with power/hotplug.
namespace XeModeSwitch {
enum Result {Applied,Restored,Rejected,Failed};
template<class IO,class Latch,class Commit> Result run(IO &io,XeMirror::Session &s,
 uint32_t pinned,unsigned oldMode,unsigned newMode,uint32_t oldWM,uint32_t newWM,Latch latch,Commit commit){
    using namespace XeMirror;
    if(!XeTiming::valid(oldMode)||!XeTiming::valid(newMode)||oldMode==newMode||!pinned||!s.running||health(io,s,pinned)!=OK)return Rejected;
    const auto surf=s.t.surf,stride=s.stride;
    const bool hdmi=s.t.hdmi!=0,pcm=s.t.pcm!=0;
    const bool qs=s.qs;
    if(finish(io,s).status!=OK||s.dirty||s.failed)return Failed;
    auto attempt=[&](unsigned mode,uint32_t wm){
        s=Session{};
        if(begin(io,s,surf,stride,wm,hdmi,pcm,mode,qs).status==OK&&
           health(io,s)==OK&&latch()&&health(io,s,pinned)==OK&&commit(mode))return true;
        if(s.dirty&&!s.failed)finish(io,s);
        return false;
    };
    if(attempt(newMode,newWM))return Applied;
    if(s.failed||s.dirty)return Failed;
    if(attempt(oldMode,oldWM))return Restored;
    return Failed;
}
}
