// SPDX-License-Identifier: BSD-2-Clause AND MIT
// Origin: Linux v6.12 intel_hdmi.c, i915_reg.h, drm_edid.c (MIT); HSW+ DIP layout and CTA AVI payload.
// Reference attribution and retained notices: licenses/XeGfx-HDMI-references.txt.
// Intel HSW+ DIP RAM layout, per Linux i915 intel_hdmi.c and i915_reg.h.
// CTA AVI for supported progressive RGB timings; no pixel repetition.
#pragma once
#include <stdint.h>
#include "xefb_hdmi_timing.h"
namespace XePacket {
constexpr uint32_t CTL=0x61200,GCP=0x61210,AVI=0x61220;
constexpr uint32_t AVI_EN=1u<<12,GCP_EN=1u<<16,OWN=AVI_EN|GCP_EN;
constexpr uint32_t OTHER=0x91f11111u; // all B packet enable bits, including legacy guards
enum class RgbRange : uint8_t { Limited=1, Full=2 };
// CTA VIC 1 and non-CTA timings use full RGB by default; other CTA
// timings use limited range. The catalogue retains exact timing IDs.
constexpr RgbRange defaultRgbRange(unsigned mode){
    return XeTiming::get(mode).vic>1?RgbRange::Limited:RgbRange::Full;
}
// Part 2 must program the actual transmitted range returned here.
constexpr RgbRange selectRgbRange(unsigned mode,bool qs,RgbRange preferred=RgbRange::Full){
    return qs?preferred:defaultRgbRange(mode);
}
// Match the transmitted range only when the sink allows selection or
// it is the mode's default; otherwise leave Q at the default (0).
constexpr unsigned quantizationCode(unsigned mode,bool qs,RgbRange actual){
    return (qs||actual==defaultRgbRange(mode))?unsigned(actual):0;
}
inline void avi(uint32_t (&words)[8],unsigned mode,bool qs,RgbRange actual) {
    uint8_t b[32]={0x82,2,13,0,0,2,0x20,0,16};
    b[7]=uint8_t(quantizationCode(mode,qs,actual)<<2);
    // DMT is not CTA VIC16: no CTA VIC and no fixed CTA aspect code.
    const auto &m=XeTiming::get(mode);
    b[8]=(uint8_t)m.vic;b[6]=(uint8_t)(m.aspect<<4);
    // For DMT, no CTA VIC or coded picture-aspect ratio.
    // HB0..HB2 + payload, deliberately exclude byte 3 (hardware ECC).
    unsigned sum=0;for(unsigned i=0;i<18;++i)sum+=b[i];
    b[4]=uint8_t(0u-sum);
    for(unsigned i=0;i<8;++i)words[i]=uint32_t(b[4*i])|(uint32_t(b[4*i+1])<<8)|
        (uint32_t(b[4*i+2])<<16)|(uint32_t(b[4*i+3])<<24);
}
// Safe default packet for a source transmitting the standard range.
inline void avi(uint32_t (&words)[8],unsigned mode=1){
    avi(words,mode,false,defaultRgbRange(mode));
}
}
