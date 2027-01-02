// SPDX-License-Identifier: BSD-2-Clause
#pragma once
#include <stdint.h>
namespace XeHdmiDrain {
constexpr uint64_t NotifyDelayNs=100000000ull,VblTailNs=500000000ull;
inline bool offline(bool on,bool physical){return !on&&physical;}
// Terminal drain differs from physical reconnect policy: no rearm is allowed.
inline bool retiring(bool on,bool physical,bool terminal){return !on&&(physical||terminal);}
inline bool terminalEligible(bool requested,bool physical,bool active,bool registered,
                             bool admitted,bool online,bool stopping){
 return requested&&!physical&&active&&registered&&admitted&&online&&!stopping;
}
inline bool delayNotify(bool on,bool physical,bool lastOnline,uint64_t elapsed){
 return offline(on,physical)&&lastOnline&&elapsed<NotifyDelayNs;
}
inline bool vbl(bool on,bool physical,bool stopping,bool enabled,bool callback,uint64_t elapsed){
 return !stopping&&enabled&&callback&&(on||(physical&&elapsed<VblTailNs));
}
inline bool drop(unsigned head,bool explicitOffline){return head==3&&explicitOffline;}
}
