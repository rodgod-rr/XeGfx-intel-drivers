// SPDX-License-Identifier: BSD-2-Clause
#include "xefb_hdmi_edid.h"
#include <cassert>
#include <vector>
#include <array>
#include <utility>
#include <cstdio>
using namespace XeHDMI;
static std::vector<uint8_t> vbt() {
    std::vector<uint8_t> a(48+22+3+5+40);
    a[0]='$'; a[1]='V'; a[2]='B'; a[3]='T';
    a[22]=48; a[24]=(uint8_t)a.size(); a[28]=48;
    auto b=a.data()+48;
    const char id[]="BIOS_DATA_BLOCK ";
    for(unsigned i=0;i<16;++i)b[i]=id[i];
    b[16]=230;b[18]=22;b[20]=70;b[22]=2;b[23]=45;
    b[29]=40; auto c=b+30;c[2]=0x12;c[16]=1;c[19]=2;
    return a;
}
struct Mock {
    uint32_t select=0, status=0, hpd=HPDB,g4=0,g5=0;
    bool active=false,nak=false,timeout=false,drop=false,bad=false,held=false;
    unsigned idx=0, off=0, sleeps=0,reads=0;
    std::array<uint8_t,256> data{};
    std::vector<std::pair<uint32_t,uint32_t>> writes;
    Mock() {
        data[0]=0;for(int i=1;i<7;i++)data[i]=255;
        data[126]=1; uint8_t sum=0;for(int i=0;i<127;i++)sum+=data[i];data[127]=-sum;
        data[128]=2;data[255]=254;
    }
    uint32_t read(uint32_t r) {
        switch(r) {
        case HPD:return hpd;
        case G0:return select;
        case G4:return g4;
        case G5:return g5;
        case G1:return 0;
        case G2: {
            uint32_t st=active ? (nak?NAK:timeout?ACTIVE:ACTIVE|(idx==128?WAITPHASE:READY)) : status;
            if(held) st|=INUSE;
            held=true;
            return st;
        }
        case G3: {
            assert(active && idx<128);
            uint32_t x=0;for(int i=0;i<4;i++)x|=uint32_t(data[off+idx++])<<(8*i);
            ++reads;if(drop&&reads==32)hpd=0;return x;
        }
        default:assert(false);return ~0u;
        }
    }
    void write(uint32_t r,uint32_t v) {
        assert(r==G0||r==G1||r==G2);
        writes.emplace_back(r,v);
        if(r==G2) {assert(v==INUSE && held); held=false;}
        else if(r==G0)select=v;
        else if(v==CLEAR||v==0||(v&(7u<<25))==STOP)active=false;
        else {assert((v&(7u<<25))==(INDEX|WAIT));active=!nak;idx=0;off=(v>>8)&255;if(nak)status=NAK;}
    }
    void delay(){++sleeps;}
};
int main() {
    auto a=vbt(); assert(vbtPin(a.data(),a.size())==2);
    assert(vbtPin(a.data(),60)==0); a[48+30+19]=0;assert(vbtPin(a.data(),a.size())==0);
    a=vbt();a[48+30+33]=1;assert(vbtPin(a.data(),a.size())==0);
    a=vbt();a[48+30+2]|=4;assert(vbtPin(a.data(),a.size())==0);
    uint8_t buf[256]={};unsigned n=0;
    Mock ok;assert(edid(ok,2,buf,n)==OK&&n==256&&ok.reads==64&&ok.select==0);
    assert(ok.writes.size()==10 && !ok.held);
    Mock multi; multi.data[126]=2;
    unsigned sum=0;for(unsigned i=0;i<127;++i)sum+=multi.data[i];
    multi.data[127]=uint8_t(0u-sum);
    assert(edid(multi,2,buf,n)==OK&&n==256&&buf[126]==2&&multi.reads==64&&!multi.held);
    Mock no;no.hpd=0;assert(edid(no,2,buf,n)==NoHPD&&n==0&&no.writes.empty());
    Mock busy;busy.select=1;assert(edid(busy,2,buf,n)==Busy&&busy.writes.empty());
    Mock bad;bad.data[10]=1;assert(edid(bad,2,buf,n)==InvalidEDID&&n==0&&bad.select==0);
    Mock removed;removed.drop=true;assert(edid(removed,2,buf,n)==Removed&&n==0&&removed.select==0);
    Mock timed;timed.timeout=true;assert(edid(timed,2,buf,n)==Timeout&&n==0&&timed.sleeps<=120&&timed.select==0);
    Mock nak;nak.nak=true;assert(edid(nak,2,buf,n)==Nak&&n==0&&nak.select==0&&nak.writes.size()==6 && !nak.held);
    Mock other;other.held=true;assert(edid(other,2,buf,n)==Busy&&other.writes.empty()&&other.held);
    Mock prior;prior.status=ACTIVE;assert(edid(prior,2,buf,n)==Busy&&prior.writes.size()==1&&!prior.held);
    assert(!busy.held && !no.held && !bad.held && !removed.held && !timed.held);
    Mock invalid;assert(edid(invalid,0,buf,n)==BadPin&&invalid.writes.empty());
    puts("HDMI DDC: VBT bounds, native DDI B, EDID 2 blocks, busy, no HPD, checksum, removal, timeout, write scope approved.");
}
