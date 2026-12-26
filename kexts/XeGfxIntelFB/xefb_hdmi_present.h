// SPDX-License-Identifier: BSD-2-Clause
// Original HDMI contribution: common admission and copy bounds, no MMIO.
#pragma once
#include <stdint.h>
namespace XeHdmiPresent {
// A framebuffer group is identified by its real PCI controller registry entry
// when the primary has no existing dependent ID. Never overwrite a foreign
// identity or a nonzero primary index.
inline bool primaryIdentity(bool idPresent,uint64_t id,bool indexPresent,bool indexNumeric,
                            uint64_t index,uint64_t pciEntryId,uint64_t &selected){
    selected=0;
    if((idPresent&&!id)||(indexPresent&&(!indexNumeric||index!=0))||(!idPresent&&!pciEntryId))return false;
    selected=idPresent?id:pciEntryId;
    return true;
}

}
