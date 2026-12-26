// SPDX-License-Identifier: BSD-2-Clause
// Origin: original XeGfx HDMI contribution, BSD-2-Clause; local V51B behavior used as reference.
#pragma once
#include <stdint.h>

namespace XeHdmiPower {
// First upstream integration policy: keep the existing, verified zero
// mask while the native HDMI profile owns the display topology. Dynamic
// restoration is deliberately not part of this policy.
enum Decision { Original, Noop, Refuse };
// At the actual mirror admission, also refuse inherited active display
// self-refresh or display C-states, not just a nonzero software mask.
inline bool hardwareSafe(uint32_t dc,uint32_t psr1,uint32_t psr2) {
    return dc==0&&((psr1|psr2)&(1u<<31))==0;
}
inline Decision decide(bool nativeProfile,bool ownedOrUncertain,
                       uint32_t current,uint32_t requested) {
    if(!nativeProfile&&!ownedOrUncertain)return Original;
    return current==0&&requested==0?Noop:Refuse;
}
}
