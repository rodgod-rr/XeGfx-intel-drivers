// SPDX-License-Identifier: BSD-2-Clause
// Synthetic EDID fixtures: no identifying display or user data.
#include "xefb_hdmi_modes.h"
#include "xefb_hdmi_eld.h"
#include "xefb_hdmi_packet.h"
#include <cassert>
#include <cstdio>
#include <cstring>
using namespace XeModes;
static void sum(uint8_t *p) {
    unsigned v=0;for(unsigned i=0;i<127;++i)v+=p[i];
    p[127]=uint8_t(0u-v);
}
static void base(uint8_t *p,unsigned ext) {
    const uint8_t head[8]={0,255,255,255,255,255,255,0};
    std::memset(p,0,128);std::memcpy(p,head,sizeof head);
    p[18]=1;p[19]=4;p[20]=0x80;p[126]=uint8_t(ext);
    for(unsigned i=38;i<54;++i)p[i]=1;
    sum(p);
}
static void displayid(uint8_t *p) {
    std::memset(p,0,128);p[0]=0x70;p[1]=0x20;sum(p);
}
static void cta(uint8_t *c,bool modes,bool audio,unsigned vcdb=0xff) {
    std::memset(c,0,128);c[0]=2;c[1]=3;
    unsigned i=4;
    if(modes){c[i++]=0x41;c[i++]=0x84;} // VIC4 native: 720p60
    if(audio){c[i++]=0x65;c[i++]=3;c[i++]=12;c[i++]=0;c[i++]=0x10;c[i++]=0;
              c[i++]=0x23;c[i++]=9;c[i++]=4;c[i++]=1;}
    if(vcdb!=0xff){c[i++]=0xe2;c[i++]=0;c[i++]=uint8_t(vcdb);}
    c[2]=uint8_t(i);sum(c);
}
static void qcheck(unsigned id,bool qs,XePacket::RgbRange actual,unsigned expected){
    uint32_t words[8]={};XePacket::avi(words,id,qs,actual);
    uint8_t b[32]={};for(unsigned j=0;j<32;++j)b[j]=uint8_t(words[j/4]>>(8*(j%4)));
    assert(((b[7]>>2)&3)==expected);
    unsigned check=0;for(unsigned j=0;j<18;++j)check+=b[j];assert(!(check&255));
}
int main(){
    uint8_t b[512]={};XeEld::Data e;
    base(b,2);cta(b+128,true,true,0x40);displayid(b+256);
    // Current two-block DDC reader: checked prefix, original count unchanged.
    assert(validEdid(b,256)&&b[126]==2&&supportsMode(b,256,3));
    assert(hdmiSink(b,256)&&pcm48(b,256)&&XeEld::make(b,256,e));
    assert(rgbQuantRangeSelectable(b,256)&&validEdid(b,384));
    assert(advertised(b,256)==advertised(b,384)&&ctaVic(b,384,4,true));
    assert(!validEdid(b,128)&&!validEdid(b,257)&&!validEdid(b,512));
    // CTA after DisplayID: parse supplied subsequent extension; do not
    // speculate about a CTA block not present in the two-block prefix.
    displayid(b+128);cta(b+256,true,true,0x40);
    assert(validEdid(b,256)&&!rgbQuantRangeSelectable(b,256)&&!supports(b,256));
    assert(validEdid(b,384)&&supportsMode(b,384,3)&&pcm48(b,384)&&XeEld::make(b,384,e));
    assert(ceaRevision(b,384)==3&&rgbQuantRangeSelectable(b,384));
    // Independent CTAs: mode in first, VSDB and PCM/QS in second.
    base(b,3);cta(b+128,true,false);cta(b+256,false,true,0x40);displayid(b+384);
    assert(validEdid(b,512)&&supportsMode(b,512,3)&&hdmiSink(b,512)&&pcm48(b,512));
    assert(rgbQuantRangeSelectable(b,512)&&XeEld::make(b,512,e));
    assert(!hdmiSink(b,256)&&!rgbQuantRangeSelectable(b,256));
    // YQ alone does not imply RGB QS; a one-byte extended block is too short.
    cta(b+256,false,true,0x80);assert(!rgbQuantRangeSelectable(b,512));
    b[256+4]=0xe1;b[256+5]=0;b[256+2]=6;sum(b+256);
    assert(validEdid(b,512)&&!rgbQuantRangeSelectable(b,512));
    // Bad checksum or malformed data collection in a supplied extension
    // prevents capability admission; an unseen checksum is not invented.
    cta(b+256,false,true,0x40);b[511]^=1;
    assert(!validEdid(b,512)&&!rgbQuantRangeSelectable(b,512)&&!XeEld::make(b,512,e));
    assert(validEdid(b,384)&&rgbQuantRangeSelectable(b,384));
    b[511]^=1;b[256+4]=0xff;sum(b+256);
    assert(!validEdid(b,512)&&advertised(b,512)==0);
    base(b,1);assert(!validEdid(b,384)); // excess bytes beyond advertised count
    // A progressive DTD in a later CTA must also be considered.
    base(b,2);displayid(b+128);cta(b+256,false,false);
    const uint8_t dtd[18]={0x66,0x21,0x50,0xb0,0x51,0x00,0x1b,0x30,0x40,
                           0x70,0x36,0x00,0xa0,0x5a,0x00,0x00,0x00,0x1e};
    std::memcpy(b+260,dtd,sizeof dtd);sum(b+256);
    assert(supportsMode(b,384,2)&&!supportsMode(b,256,2));
    // No reads beyond a tiny buffer on invalid length.
    uint8_t tiny=0;
    assert(!validEdid(&tiny,1)&&!rgbQuantRangeSelectable(&tiny,1));
    // HDMI RGB Q policy for the complete validated catalogue.
    using XePacket::RgbRange;
    for(unsigned id=1;id<=XeTiming::Count;++id){
        const auto expected=XeTiming::get(id).vic>1?RgbRange::Limited:RgbRange::Full;
        assert(XePacket::defaultRgbRange(id)==expected);
        assert(XePacket::selectRgbRange(id,false)==expected);
        assert(XePacket::selectRgbRange(id,true)==RgbRange::Full);
        qcheck(id,false,expected,unsigned(expected));
        qcheck(id,true,RgbRange::Full,2);qcheck(id,true,RgbRange::Limited,1);
        qcheck(id,false,RgbRange::Full,expected==RgbRange::Full?2:0);
        qcheck(id,false,RgbRange::Limited,expected==RgbRange::Limited?1:0);
    }
    puts("HDMI review: checked EDID prefixes, multiple CTAs, ELD, malformed rejection, RGB QS and Q/checksum across 38 modes passed.");
}
