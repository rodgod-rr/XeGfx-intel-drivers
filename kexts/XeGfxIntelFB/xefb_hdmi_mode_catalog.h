// SPDX-License-Identifier: BSD-2-Clause
// Origin: Original XeGfx HDMI mode catalogue policy; relies on xefb_hdmi_modes.h.
// Reference attribution and retained notices: licenses/XeGfx-HDMI-references.txt.
#pragma once
#include "xefb_hdmi_modes.h"
namespace XeModeCatalog {
inline uint64_t caps(bool all,const uint8_t *e,unsigned n){
 const uint64_t mask=XeModes::advertised(e,n);return all?mask:(mask&1);
}
inline unsigned count(bool all){return all?XeTiming::Count:1;}
inline bool known(bool all,unsigned mode){return mode==1||(all&&XeTiming::valid(mode));}
inline bool allowed(uint64_t mask,unsigned mode){return XeTiming::valid(mode)&&(mask?(mask&(1ull<<(mode-1))):mode==1);}
inline unsigned defaultMode(const uint8_t *e,unsigned n,uint64_t mask){return XeModes::preferredMode(e,n,mask);}
}
