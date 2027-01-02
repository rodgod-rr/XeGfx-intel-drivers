// SPDX-License-Identifier: BSD-2-Clause
// Origin: original XeGfx HDMI contribution, BSD-2-Clause; V51B was the contributor’s earlier Dell-specific HDMI experiment, not an upstream version.
#pragma once
#include <stdint.h>
namespace XeBootGop {
// For the verified Dell 1080p linear GOP at GGTT zero only.
// A zero surface address is valid; stride zero denotes uninitialized cache.
struct Snapshot {
    uint32_t stride, surface, live, control, size, offset;
};
constexpr bool accept(bool copyBoot, bool idle, bool mapped, bool uncached,
                      const Snapshot &s) {
    return copyBoot && idle && mapped && uncached &&
        s.stride==0x78 && s.surface==0 && s.live==s.surface &&
        s.control==0x84000008 && s.size==0x0437077f && s.offset==0;
}
}
