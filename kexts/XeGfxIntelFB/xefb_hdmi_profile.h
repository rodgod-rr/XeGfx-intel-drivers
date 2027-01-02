// SPDX-License-Identifier: BSD-2-Clause
// Origin: original XeGfx HDMI contribution, BSD-2-Clause; V51B was the contributor’s earlier Dell-specific HDMI experiment, not an upstream version.
#pragma once
#include "xefb_hdmi_edid.h"
namespace XeHdmiProfile {
inline bool dellBoard(unsigned device,unsigned revision,uint32_t subsystem){
    return device==0x9a49&&revision==3&&subsystem==0x0b241028u;
}
// A narrowly supported board may opt in. No override of a missing or
// incompatible VBT record, active mux, or non-native core profile.
inline bool requested(unsigned opt,unsigned native,bool noflip,bool mux,bool board){
    return opt==1&&native==1&&noflip&&!mux&&board;
}
inline bool admitted(bool want,bool mmio,XeHDMI::Route route){
    return want&&mmio&&route.supportedDell();
}
enum Phase {Idle,Preparing,Prepared,Active,Down,Blocked};
// Boot-only grace for transient WSAA sleep, not PM or hibernate. No phase
// mutation, no access to hardware, and no previous successful activation.
constexpr uint64_t InitialWsGraceNs=30000000000ull;
inline bool preserveInitialWsSleep(bool boot,bool wsSleep,Phase phase,bool published,
                                  bool clean,bool awake,bool everActive,uint64_t elapsed){
    return boot&&wsSleep&&phase==Prepared&&published&&clean&&awake&&!everActive&&elapsed<InitialWsGraceNs;
}
struct State {
    Phase phase=Idle;
    bool begin(){if(phase!=Idle)return false;phase=Preparing;return true;}
    bool prepared(){if(phase!=Preparing)return false;phase=Prepared;return true;}
    bool activate(){if(phase!=Prepared)return false;phase=Active;return true;}
    bool transitionNeedsStop(bool memory,bool published) const {return phase!=Idle||memory||published;}
    void powerDown(bool cleaned){if(phase!=Blocked)phase=cleaned?Down:Blocked;}
    void failure(bool safe){if(phase!=Blocked)phase=safe?Down:Blocked;}
    // First contribution deliberately does not rearm automatically on wake,
    // different sink, or unplug. New policy belongs to the hotplug PR.
};
}
