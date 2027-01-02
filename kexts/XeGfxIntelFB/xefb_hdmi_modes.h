// SPDX-License-Identifier: BSD-2-Clause AND MIT
// Origin: Linux v6.12 drm_edid.c (MIT); independently written EDID/CTA matching of standard timings.
// Reference attribution and retained notices: licenses/XeGfx-HDMI-references.txt.
#pragma once
#include <stdint.h>
#include <stddef.h>
#include "xefb_hdmi_timing.h"
namespace XeModes {
constexpr unsigned TransportBytes=512, ReceiptBytes=2*TransportBytes+128;
inline bool checksum(const uint8_t *p){unsigned sum=0;for(unsigned i=0;i<128;++i)sum+=p[i];return (sum&255)==0;}
// n is the available contiguous byte count, not the advertised total.
// The two-block DDC probe deliberately returns a checked prefix when the
// base advertises more extensions. Never inspect an uncollected block.
inline bool validEdid(const uint8_t *p,unsigned n){
 const uint8_t sig[]={0,255,255,255,255,255,255,0};
 if(!p||n<128||n%128||n/128>256)return false;
 if(!checksum(p)||p[18]!=1||!(p[20]&0x80)||n/128>unsigned(p[126])+1||
    (n==128&&p[126]))return false;
 for(unsigned i=0;i<8;++i)if(p[i]!=sig[i])return false;
 for(unsigned off=128;off<n;off+=128){
  const auto *c=p+off;if(!checksum(c))return false;
  if(c[0]!=2)continue; // unknown/DisplayID extension not interpreted
  const unsigned end=c[2];if(!end)continue;
  if(end<4||end>127)return false;
  for(unsigned i=4;i<end;){const unsigned len=c[i++]&31;if(len>end-i)return false;i+=len;}
 }
 return true;
}
// Only after validEdid(). Iterate every actually supplied CTA extension.
template<class F> inline bool anyCtaUnchecked(const uint8_t *p,unsigned n,F f){
 for(unsigned off=128;off<n;off+=128)if(p[off]==2&&f(p+off))return true;
 return false;
}
inline bool dtdMode(const uint8_t *d,const XeTiming::Mode &m){
 const unsigned clk=d[0]|(unsigned(d[1])<<8);
 const unsigned h=d[2]|(unsigned(d[4]&0xf0)<<4),hb=d[3]|(unsigned(d[4]&15)<<8);
 const unsigned v=d[5]|(unsigned(d[7]&0xf0)<<4),vb=d[6]|(unsigned(d[7]&15)<<8);
 const unsigned hs=d[8]|(unsigned(d[11]&0xc0)<<2),hw=d[9]|(unsigned(d[11]&0x30)<<4);
 const unsigned vs=(d[10]>>4)|(unsigned(d[11]&0x0c)<<2),vw=(d[10]&15)|(unsigned(d[11]&3)<<4);
 return clk*10==m.khz&&h==m.h&&hb==m.ht-m.h&&v==m.v&&vb==m.vt-m.v&&
        hs==m.hs-m.h&&hw==m.he-m.hs&&vs==m.vs-m.v&&vw==m.ve-m.vs&&
        (d[17]&0x98)==0x18&&(d[17]&6)==(m.polarity<<1);
}
inline bool ctaVicUnchecked(const uint8_t *p,unsigned n,unsigned vic,bool nativeOnly=false){
 if(!vic)return false;
 return anyCtaUnchecked(p,n,[&](const uint8_t *c){
  const unsigned end=c[2];if(end<4)return false;
  for(unsigned i=4;i<end;){
   unsigned tag=c[i]>>5,len=c[i]&31;++i;
   if(tag==2)for(unsigned j=0;j<len;++j)if((c[i+j]&127)==vic&&(!nativeOnly||(c[i+j]&128)))return true;
   i+=len;
  }
  return false;
 });
}
inline bool ctaVic(const uint8_t *p,unsigned n,unsigned vic,bool nativeOnly=false){
 return validEdid(p,n)&&ctaVicUnchecked(p,n,vic,nativeOnly);
}
inline bool stdPair(const uint8_t *p,const uint8_t *q,const XeTiming::Mode &m){
 if(!m.standard||q[0]<0x20||(q[0]==1&&q[1]==1))return false;
 unsigned h=(q[0]+31u)*8u,v=0;
 switch(q[1]>>6){case 0:v=p[19]<3?h:h*10/16;break;case 1:v=h*3/4;break;case 2:v=h*4/5;break;case 3:v=h*9/16;break;}
 if(h!=m.h||v!=m.v||60u+(q[1]&63)!=m.standard)return false;
 // When several non-RB DMT candidates share this shorthand, require an
 // explicit DTD instead of guessing a clock/polarity.
 unsigned matches=0;
 for(const auto &t:XeTiming::modes)if(t.standard==m.standard&&t.h==h&&t.v==v)++matches;
 return matches==1;
}
inline bool established(const uint8_t *p,const XeTiming::Mode &m){
 if(m.h==640&&m.v==480&&m.khz==25175)return p[35]&0x20;
 if(m.h==800&&m.v==600&&m.khz==36000)return p[35]&2;
 if(m.h==800&&m.v==600&&m.khz==40000)return p[35]&1;
 if(m.h==1024&&m.v==768&&m.khz==65000)return p[36]&8;
 return false;
}
inline bool advertisedUnchecked(const uint8_t *p,unsigned n,unsigned id){
 if(!XeTiming::valid(id))return false;
 const auto &m=XeTiming::get(id);
 if(ctaVicUnchecked(p,n,m.vic))return true;
 // Detailed timings take precedence over standard shorthand.
 for(unsigned i=54;i<=108;i+=18)if(dtdMode(p+i,m))return true;
 if(anyCtaUnchecked(p,n,[&](const uint8_t *c){
  if(c[2]<4)return false;
  for(unsigned i=c[2];i+18<=127;i+=18)if(dtdMode(c+i,m))return true;
  return false;
 }))return true;
 if(established(p,m))return true;
 for(unsigned i=38;i<54;i+=2)if(stdPair(p,p+i,m))return true;
 // Additional standard timing descriptors (0xFA) in the base block.
 for(unsigned i=54;i<=108;i+=18)
  if(p[i]==0&&p[i+1]==0&&p[i+2]==0&&p[i+3]==0xfa&&p[i+4]==0)
   for(unsigned j=5;j+1<=16;j+=2)if(stdPair(p,p+i+j,m))return true;
 return false;
}
inline uint64_t advertised(const uint8_t *p,unsigned n){
 if(!validEdid(p,n))return 0;
 uint64_t m=0;
 for(unsigned id=1;id<=XeTiming::Count;++id){uint32_t a,b;if(advertisedUnchecked(p,n,id)&&XeTiming::pll(id,a,b))m|=1ull<<(id-1);}
 return m;
}
inline bool supportsMode(const uint8_t *p,unsigned n,unsigned id){return XeTiming::valid(id)&&(advertised(p,n)&(1ull<<(id-1)));}
inline bool supports(const uint8_t *p,unsigned n){return advertised(p,n)!=0;}
inline unsigned preferredMode(const uint8_t *p,unsigned n,uint64_t mask){
 if(!mask||!validEdid(p,n))return 1;
 auto has=[&](unsigned id){return (mask&(1ull<<(id-1)))!=0;};
 if(p[24]&2)for(unsigned id=1;id<=XeTiming::Count;++id)if(has(id)&&dtdMode(p+54,XeTiming::get(id)))return id;
 if(has(1))return 1; // proven full-HD fallback over CTA-native lower rates
 for(unsigned id=1;id<=XeTiming::Count;++id)if(has(id)&&ctaVicUnchecked(p,n,XeTiming::get(id).vic,true))return id;
 unsigned best=0;uint64_t score=0;
 for(unsigned id=1;id<=XeTiming::Count;++id)if(has(id)){
  const auto &m=XeTiming::get(id);const uint64_t s=uint64_t(m.h)*m.v*100000+m.millihz;
  if(s>score){score=s;best=id;}
 }
 return best?best:1;
}
inline int hex(char c){return c>='0'&&c<='9'?c-'0':c>='a'&&c<='f'?c-'a'+10:-1;}
template<size_t Capacity> inline bool decode(const char *s,uint8_t (&out)[Capacity],unsigned &n) {
    n=0;if(!s)return false;
    const char pref[]="HDMI-V1 status=0 pin=2 bytes=";
    for(unsigned i=0;i<sizeof(pref)-1;++i)if(s[i]!=pref[i])return false;
    s+=sizeof(pref)-1;
    unsigned size=0;
    for(unsigned i=0;i<3;++i){if(s[i]<'0'||s[i]>'9')return false;size=size*10+unsigned(s[i]-'0');}
    if(!size||size%128||size>TransportBytes||size>Capacity)return false;
    s+=3;const char sep[]=" edid=";for(unsigned i=0;i<sizeof(sep)-1;++i)if(s[i]!=sep[i])return false;
    s+=sizeof(sep)-1;
    for(unsigned i=0;i<size;++i){
        int a=hex(*s++);if(a<0)return false;
        int b=hex(*s++);if(b<0)return false;
        out[i]=uint8_t((a<<4)|b);
    }
    if(*s)return false;
    n=size;return true;
}
// A valid HDMI VSDB identifies the HDMI sink. A DVI-only EDID retains DVI mode.
inline bool hdmiSink(const uint8_t *p,unsigned n) {
 if(!supports(p,n))return false;
 return anyCtaUnchecked(p,n,[](const uint8_t *c){
  const unsigned end=c[2];
  for(unsigned i=4;i<end;){
   unsigned tag=c[i]>>5,len=c[i]&31;++i;
   if(tag==3&&len>=5&&c[i]==3&&c[i+1]==12&&c[i+2]==0)return true;
   i+=len;
  }
  return false;
 });
}
inline bool pcm48(const uint8_t *p,unsigned n) {
 if(!hdmiSink(p,n))return false;
 return anyCtaUnchecked(p,n,[](const uint8_t *c){
  const unsigned end=c[2];
  for(unsigned i=4;i<end;){
   unsigned tag=c[i]>>5,len=c[i]&31;++i;
   if(tag==1&&len%3==0)for(unsigned j=0;j<len;j+=3)
    if((c[i+j]>>3)==1&&(c[i+j]&7)>=1&&(c[i+j+1]&4)&&(c[i+j+2]&1))return true;
   i+=len;
  }
  return (c[3]&0x40)!=0; // basic audio: LPCM stereo 32/44.1/48kHz 16-bit
 });
}
inline unsigned ceaRevision(const uint8_t *p,unsigned n){
 if(!validEdid(p,n))return 0;
 unsigned rev=0;
 (void)anyCtaUnchecked(p,n,[&](const uint8_t *c){if(c[1]>rev)rev=c[1];return false;});
 return rev;
}
// CTA extended tag 0: Video Capability Data Block. QS is bit 6 of
// the capability byte, distinct from YQ's bit 7 (YCbCr range).
inline bool rgbQuantRangeSelectable(const uint8_t *p,unsigned n){
 if(!validEdid(p,n))return false;
 return anyCtaUnchecked(p,n,[](const uint8_t *c){
  const unsigned end=c[2];
  for(unsigned i=4;i<end;){
   unsigned tag=c[i]>>5,len=c[i]&31;++i;
   if(tag==7&&len>=2&&c[i]==0&&(c[i+1]&0x40))return true;
   i+=len;
  }
  return false;
 });
}
inline bool accepts(const char *s){uint8_t b[TransportBytes];unsigned n;return decode(s,b,n)&&supports(b,n);}
}
