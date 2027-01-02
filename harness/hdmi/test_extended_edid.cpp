#include "xefb_hdmi_edid.h"
#include "xefb_hdmi_modes.h"
#include "xefb_hdmi_eld.h"
#include <cassert>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <string>
#include <vector>
using namespace XeHDMI;
struct Mock {
    uint8_t ed[512]={};
    uint32_t g0=0,g1=0,g3=0,hpd=HPDB;
    unsigned seg=0,pos=0,base=0,starts=0,segments=0,stops=0,releases=0;
    enum Phase{None,Seg,Data,NAKed,Stalled} phase=None;
    bool segmentNak=false,segmentTimeout=false,removed=false,semaphoreBusy=false;
    std::vector<uint32_t> commands;
    static void sum(uint8_t *p){unsigned s=0;for(unsigned i=0;i<127;++i)s+=p[i];p[127]=uint8_t(0u-s);}
    Mock(unsigned ext){
        for(unsigned i=1;i<=6;++i){ed[i]=255;} ed[18]=1;ed[19]=4;ed[20]=0x80;ed[126]=uint8_t(ext);
        sum(ed);
        for(unsigned i=1;i<4;++i){ed[i*128]=0x70;ed[i*128+1]=uint8_t(i);sum(ed+i*128);}
    }
    void cta(unsigned block,bool qs){
        auto *p=ed+128*block;memset(p,0,128);
        p[0]=2;p[1]=3;p[2]=15;p[3]=0x40;p[4]=0x41;p[5]=16;
        p[6]=0x65;p[7]=3;p[8]=12;p[9]=0;p[12]=0xe2;p[13]=0;p[14]=qs?0x40:0;sum(p);
    }
    uint32_t read(uint32_t a){
        if(a==HPD)return hpd;
        if(a==G0)return g0;
        if(a==G1)return g1;
        if(a==G2){
            if(semaphoreBusy)return INUSE;
            if(phase==Seg)return ACTIVE|WAITPHASE;
            if(phase==Data)return ACTIVE|(pos==128?WAITPHASE:READY);
            if(phase==NAKed)return NAK;
            if(phase==Stalled)return STALL|ACTIVE;
            return 0;
        }
        if(a==G3){
            assert(phase==Data&&pos<=124&&base+pos+3<sizeof ed);
            uint32_t v=0;for(unsigned i=0;i<4;++i)v|=uint32_t(ed[base+pos++])<<(8*i);return v;
        }
        return 0;
    }
    void write(uint32_t a,uint32_t x){
        if(a==G0){g0=x;return;}
        if(a==G2){assert(x==INUSE);++releases;return;}
        if(a==G3){g3=x;return;}
        assert(a==G1);
        commands.push_back(x);
        if(x==(VALID|STOP)){++stops;phase=None;seg=0;g1=0;return;}
        if(x==CLEAR||x==0){phase=None;seg=0;g1=0;return;}
        g1=x;
        if(x==(VALID|WAIT|(1u<<16)|(0x30u<<1))){
            ++segments;assert(g3==1&&g0==2&&phase==None);
            seg=g3;phase=segmentNak?NAKed:segmentTimeout?Stalled:Seg;
            if(removed)hpd=0;
            return;
        }
        const unsigned offset=(x>>8)&255;
        assert(x==(VALID|INDEX|WAIT|(128u<<16)|(offset<<8)|(0x50u<<1)|1u));
        assert(phase==None||phase==Seg);
        ++starts;phase=Data;pos=0;base=seg*256+offset;
    }
    void delay(){}
};
static std::string receipt(const uint8_t *p,unsigned n){
    char b[80];std::snprintf(b,sizeof b,"HDMI-V1 status=0 pin=2 bytes=%u edid=",n);
    std::string s=b;
    for(unsigned i=0;i<n;++i){std::snprintf(b,sizeof b,"%02x",p[i]);s+=b;}
    return s;
}
int main(){
    for(unsigned ext:{0u,1u,2u,3u,4u,255u}){
        Mock io(ext);uint8_t b[512]={};unsigned n=0;
        if(ext)io.cta(ext>=2?2:1,true);
        assert(edid(io,2,b,n,sizeof b)==OK);
        unsigned count=ext>=3?4:ext+1;
        assert(n==128*count&&!memcmp(b,io.ed,n));
        assert(io.starts==count&&io.stops==count&&io.releases==count);
        assert(io.segments==(count>2?count-2:0)); // no 0x30 on older sinks
        assert(b[126]==ext&&XeModes::validEdid(b,n));
        if(ext){assert(XeModes::rgbQuantRangeSelectable(b,n));XeEld::Data e;assert(XeEld::make(b,n,e));}
        uint8_t dec[512]={};unsigned decoded=0;
        auto s=receipt(b,n);assert(XeModes::decode(s.c_str(),dec,decoded)&&decoded==n&&!memcmp(dec,b,n));
        uint8_t narrow[256]={};unsigned nd=0;
        assert(XeModes::decode(s.c_str(),narrow,nd)==(n<=256));
        assert(!XeModes::decode(s.substr(0,s.size()-2).c_str(),dec,decoded));
    }
    {Mock io(2);uint8_t b[256]={};unsigned n=0;
     assert(edid(io,2,b,n,sizeof b)==OK&&n==256&&io.segments==0);}
    {Mock io(2);uint8_t b[512]={};unsigned n=99;io.segmentNak=true;
     assert(edid(io,2,b,n,sizeof b)==Nak&&n==0&&io.starts==2&&io.segments==1&&io.releases==3);}
    {Mock io(2);uint8_t b[512]={};unsigned n=99;io.segmentTimeout=true;
     assert(edid(io,2,b,n,sizeof b)==Timeout&&n==0&&io.starts==2&&io.stops==3);}
    {Mock io(2);uint8_t b[512]={};unsigned n=99;io.removed=true;
     assert(edid(io,2,b,n,sizeof b)==Removed&&n==0&&io.starts==2);}
    {Mock io(3);uint8_t b[512]={};unsigned n=99;io.ed[383]^=1;
     assert(edid(io,2,b,n,sizeof b)==InvalidEDID&&n==0&&io.starts==3);}
    {Mock io(3);uint8_t b[512]={};unsigned n=99;io.semaphoreBusy=true;
     assert(edid(io,2,b,n,sizeof b)==Busy&&n==0&&io.commands.empty()&&io.releases==0);}
    {Mock io(3);uint8_t b[512]={};unsigned n=99;
     assert(edid(io,2,b,n,513)==BadPin&&io.commands.empty()&&n==0);
     assert(block(io,2,0,b,2)==BadPin&&io.commands.empty());}
    std::cout<<"V51B: EDID 128/256/384/512, 0x30 only for segment one, repeated-start ordering, prefix cap, checksum/NAK/timeout/unplug/busy refusal, bounded decoder and later CTA/QS/ELD passed.\n";
}
