// SPDX-License-Identifier: BSD-2-Clause AND MIT
// Origin: Linux v6.12 drm_edid.c (drm_edid_to_eld), drm_eld.h (MIT); Intel TGL PRM vol. 2c AUD_EDID_DATA (register-format reference).
// Reference attribution and retained notices: licenses/XeGfx-HDMI-references.txt.
// ELD v2 baseline from the actual CTA EDID, limited to conservative 2ch/48kHz/16-bit.
// Intel TGL PRM vol 2c AUD_EDID_DATA; Linux v6.12 drm_edid_to_eld/drm_eld.h.
#pragma once
#include "xefb_hdmi_modes.h"
namespace XeEld {
constexpr unsigned Words=12,Bytes=Words*4;
struct Data {uint8_t bytes[Bytes]={};unsigned len=0;};
inline bool make(const uint8_t *p,unsigned n,Data &e) {
    e=Data{};
    if(!XeModes::pcm48(p,n))return false;
    unsigned mnl=0;
    for(unsigned i=54;i<=108;i+=18){
        if(p[i]||p[i+1]||p[i+2]||p[i+3]!=0xfc||p[i+4])continue;
        for(unsigned j=5;j<=17;++j){uint8_t c=p[i+j];if(c==10||c==0)break;
            if(c<32||c>126)return false;
            e.bytes[20+mnl++]=c;}
        while(mnl&&e.bytes[20+mnl-1]==' ')e.bytes[20+--mnl]=0;
        break;
    }
    // The HDMI sink explicitly advertises basic audio or a qualifying SAD.
    // Intentionally offer only the validated LPCM profile for the first test.
    e.bytes[0]=2u<<3;e.bytes[2]=uint8_t((16+mnl+3+3)/4);
    const unsigned rev=XeModes::ceaRevision(p,n);
    e.bytes[4]=uint8_t((rev<=3?rev:3)<<5)|uint8_t(mnl);
    e.bytes[5]=1u<<4;e.bytes[7]=1; // stereo front L/R only
    e.bytes[8]=1; // stable physical DDI B
    e.bytes[16]=p[8];e.bytes[17]=p[9];e.bytes[18]=p[10];e.bytes[19]=p[11];
    e.bytes[20+mnl]=9;e.bytes[21+mnl]=4;e.bytes[22+mnl]=1;
    e.len=4+4*e.bytes[2];
    return e.len<=Bytes;
}
inline uint32_t word(const Data &e,unsigned i){
    return uint32_t(e.bytes[4*i])|(uint32_t(e.bytes[4*i+1])<<8)|
           (uint32_t(e.bytes[4*i+2])<<16)|(uint32_t(e.bytes[4*i+3])<<24);
}
}
