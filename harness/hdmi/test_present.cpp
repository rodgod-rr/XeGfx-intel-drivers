// SPDX-License-Identifier: BSD-2-Clause
#include "xefb_hdmi_present.h"
#include <cassert>
#include <cerrno>
#include <cstdio>
#include <initializer_list>
using namespace XeHdmiPresent;
int main(){
    // Simulate XNU's EAGAIN-only retry loop without executing a kernel call.
    for(int r: {0,EAGAIN,EBUSY,EINVAL,ENXIO,EIO,EPERM}){
        unsigned calls=0; int result=0;
        do { ++calls; result=terminalSysctlError(r,EAGAIN,EBUSY); }
        while(result==EAGAIN&&calls<1000);
        assert(calls==1 && result==(r==EAGAIN?EBUSY:r));
    }
    uint64_t selected=0;
    assert(primaryIdentity(false,0,false,false,0,0x100000555,selected)&&selected==0x100000555);
    assert(primaryIdentity(true,42,true,true,0,0x100000555,selected)&&selected==42);
    assert(primaryIdentity(true,42,false,false,0,0,selected)&&selected==42);
    assert(primaryIdentity(false,0,true,true,0,55,selected)&&selected==55);
    assert(!primaryIdentity(true,0,false,false,0,55,selected)&&selected==0);
    assert(!primaryIdentity(false,0,true,false,0,55,selected));
    assert(!primaryIdentity(false,0,true,true,1,55,selected));
    assert(!primaryIdentity(false,0,false,false,0,0,selected));
    std::puts("PR4-R3: XNU EAGAIN terminal conversion and real PCI framebuffer group/foreign-index refusal passed.");

    for(unsigned s=Idle;s<=Blocked;++s)for(unsigned c=0;c<=5;++c){
        const bool expected=(c==0&&s<Stopped)||(c>=1&&c<=3&&s==c-1);
        assert(can((Stage)s,c)==expected);
    }
    assert(group(true,true,true,true,true,42,42,1));
    for(unsigned bit=0;bit<5;++bit)
        assert(!group(bit!=0,bit!=1,bit!=2,bit!=3,bit!=4,42,42,1));
    assert(!group(true,true,true,true,true,42,43,1));
    assert(!group(true,true,true,true,true,0,0,1));
    assert(!group(true,true,true,true,true,42,42,0));
    constexpr uint64_t kva=0x20000000,pa=0x30000000,ak=0x40000000,ap=0x50000000;
    assert(target(kva,pa,Bytes,1920,1080,7680,ak,ap,Bytes));
    assert(target(kva,pa,Bytes,1360,768,7680,ak,ap,Bytes));
    assert(!target(kva,ap,Bytes,1920,1080,7680,ak,ap,Bytes));
    assert(!target(ak,pa,Bytes,1920,1080,7680,ak,ap,Bytes));
    assert(!target(kva,pa+1,Bytes,1920,1080,7680,ak,ap,Bytes));
    assert(!target(kva,pa,Bytes-1,1920,1080,7680,ak,ap,Bytes));
    assert(!target(kva,pa,Bytes,1921,1080,7680,ak,ap,Bytes));
    assert(!target(kva,pa,Bytes,1920,1080,7680,0,ap,Bytes));
    assert(!separate(UINT64_MAX-2,4,100,100));
    constexpr uint64_t src=0x60000000;
    for(unsigned w: {640u,1280u,1360u,1920u}) {
        const unsigned h=768,p=w*4;
        assert(plan(src,uint64_t(h)*p,w,h,p,kva,Bytes,w,h,7680)==Rows);
        assert(plan(src,uint64_t(h)*p-1,w,h,p,kva,Bytes,w,h,7680)==Reject);
        assert(plan(src,uint64_t(h)*p,w,h,p,kva,Bytes,w+1,h,7680)==Reject);
    }
    assert(plan(kva,Bytes,1920,1080,7680,kva,Bytes,1920,1080,7680)==Same);
    assert(plan(kva,Bytes,1360,768,5440,kva,Bytes,1360,768,7680)==Reject);
    assert(plan(kva+4,Bytes,1920,1080,7680,kva,Bytes,1920,1080,7680)==Reject);
    assert(plan(src,Bytes,1920,1080,7680,kva,Bytes-1,1920,1080,7680)==Reject);
    assert(plan(UINT64_MAX-10,Bytes,1920,1080,7680,kva,Bytes,1920,1080,7680)==Reject);
    std::puts("PR3 present: explicit stages, same PCI/group/index, distinct physical and virtual scanout, copy extent/stride, overflow, alias and overlap rejected.");
}
