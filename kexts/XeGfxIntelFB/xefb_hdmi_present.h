// SPDX-License-Identifier: BSD-2-Clause
// Original HDMI contribution: common admission and copy bounds, no MMIO.
#pragma once
#include <stdint.h>
namespace XeHdmiPresent {
constexpr unsigned PanelSlot=4, ExternalSlot=3, DependentIndex=1;
constexpr uint64_t Pitch=7680, Bytes=8294400;
enum Stage { Idle, Prepared, Bound, Active, Stopped, Blocked };
// XNU retries an entire userland sysctl when the handler returns EAGAIN.
// Never expose a retryable result from an explicit hardware command.
inline int terminalSysctlError(int result,int again,int busy){
    return result==again?busy:result;
}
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

inline bool can(Stage s,unsigned command) {
    return (command==1&&s==Idle)||(command==2&&s==Prepared)||
           (command==3&&s==Bound)||(command==0&&s!=Stopped&&s!=Blocked);
}
inline bool group(bool primaryClass,bool hdmiClass,bool nubClass,bool samePci,
                  bool marker,uint64_t primaryId,uint64_t childId,unsigned index) {
    return primaryClass&&hdmiClass&&nubClass&&samePci&&marker&&
           primaryId&&primaryId==childId&&index==DependentIndex;
}
inline bool interval(uint64_t base,uint64_t n) {
    return base&&n&&base<=UINT64_MAX-n;
}
inline bool separate(uint64_t a,uint64_t an,uint64_t b,uint64_t bn) {
    return interval(a,an)&&interval(b,bn)&&(a+an<=b||b+bn<=a);
}
inline bool target(uint64_t kva,uint64_t pa,uint64_t n,unsigned w,unsigned h,unsigned pitch,
                   uint64_t panelKva,uint64_t panelPa,uint64_t panelN) {
    return w>=640&&w<=1920&&h>=480&&h<=1080&&pitch==Pitch&&n==Bytes&&
           !(pa&4095)&&separate(kva,n,panelKva,panelN)&&separate(pa,n,panelPa,panelN);
}
enum Copy { Reject, Same, Rows };
inline Copy plan(uint64_t src,uint64_t srcN,unsigned w,unsigned h,unsigned stride,
                 uint64_t dst,uint64_t dstN,unsigned dw,unsigned dh,unsigned dp) {
    if(w!=dw||h!=dh||w<640||w>1920||h<480||h>1080||
       dp!=Pitch||dstN!=Bytes||(stride&3)||stride<uint64_t(w)*4||stride>131072||
       uint64_t(stride)*h>srcN||uint64_t(dp)*h>dstN||
       !interval(src,srcN)||!interval(dst,dstN))return Reject;
    if(src==dst)return stride==dp?Same:Reject;
    return separate(src,srcN,dst,dstN)?Rows:Reject;
}
// Intel X layout: 512 B x 8 rows, 4 KiB per tile, no swizzle in the
// supported path. The full padded source extent must already pass plan().
// An in-place conversion or partial tile-row allocation is never admitted.
constexpr unsigned XTileBytes=512,XTileRows=8,XTileSize=4096;
inline bool canUntile(Copy copy,unsigned w,unsigned h,unsigned stride,unsigned dp) {
    return copy==Rows&&w>=640&&w<=1920&&h>=480&&h<=1080&&
           stride>=uint64_t(w)*4&&stride<=131072&&dp==Pitch&&
           !(stride%XTileBytes)&&!(h%XTileRows);
}
// Called only for an admitted tiled copy. Copy exactly visible bytes; no
// destination padding, no write to the source, no new mapping or scanout.
template<class Span> inline void visibleTileSpans(unsigned w,unsigned h,unsigned stride,unsigned dp,Span span) {
    const unsigned row=w*4u;
    for(unsigned y=0;y<h;++y)for(unsigned at=0;at<row;at+=XTileBytes){
        const unsigned n=row-at<XTileBytes?row-at:XTileBytes;
        const uint64_t src=uint64_t(y/XTileRows)*XTileRows*stride+
            uint64_t(at/XTileBytes)*XTileSize+uint64_t(y%XTileRows)*XTileBytes;
        span(uint64_t(y)*dp+at,src,n);
    }
}
}
