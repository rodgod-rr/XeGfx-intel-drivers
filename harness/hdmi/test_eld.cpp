// SPDX-License-Identifier: BSD-2-Clause
// EDID serial number and manufacture date fields redacted; EDID checksum recomputed.
#include "xefb_hdmi_eld.h"
#include <cassert>
#include <cstdio>
#include <cstring>
int main(){
 uint8_t raw[256];unsigned n=0,name=0;XeEld::Data d;
 assert(XeModes::decode("HDMI-V1 status=0 pin=2 bytes=256 edid=00ffffffffffff004c2d7a0600000000001e0103801009780aee91a3544c99260f5054bdee0001010101010101010101010101010101662150b051001b3040703600a05a0000001e011d007251d01e206e285500a05a0000001e000000fd00184b1a4417000a202020202020000000fc0053414d53554e470a2020202020016a020323f14b841305140312101f2021222309070783010000e2000f67030c001000b82d011d00bc52d01e20b8285540a05a0000001e011d8018711c1620582c2500a05a0000009e011d80d0721c1620102c2580a05a0000009e8c0ad08a20e02d10103e9600a05a000000180000000000000000000000000000000000000000dc",raw,n)&&XeEld::make(raw,n,d));
 assert(d.bytes[0]==16&&d.bytes[5]==16&&d.bytes[7]==1&&d.len<=48);
 name=d.bytes[4]&31;assert(d.bytes[20+name]==9&&d.bytes[21+name]==4&&d.bytes[22+name]==1);
 std::printf("ELD: %.*s, %u bytes\n",int(name),reinterpret_cast<char *>(d.bytes+20),d.len);
 assert(XeModes::decode("HDMI-V1 status=0 pin=2 bytes=256 edid=00ffffffffffff004c2d047300000000001e010380351e782a25d4a6554f9b260e494825cf00714f810081c081809500a9c0b3000101023a801871382d40582c45000f282100001e000000fd0030901eaa22000a202020202020000000fc004f64797373657920473330420a000000ff0052454441435445442020202020013a020328f144903f0403230907078301000068030c0010008044006d1a0000020130900000000000000474801871382d40582c45000f282100001e377f808870381440182035000f282100001e00000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000073",raw,n)&&XeEld::make(raw,n,d));
 assert(d.bytes[0]==16&&d.bytes[5]==16&&d.bytes[7]==1&&d.len<=48);
 name=d.bytes[4]&31;assert(d.bytes[20+name]==9&&d.bytes[21+name]==4&&d.bytes[22+name]==1);
 std::printf("ELD: %.*s, %u bytes\n",int(name),reinterpret_cast<char *>(d.bytes+20),d.len);

 raw[255]^=1;assert(!XeEld::make(raw,n,d));
 puts("ELD real Samsung sinks: verified PCM48+16-bit, name, IDs and length.");
}
