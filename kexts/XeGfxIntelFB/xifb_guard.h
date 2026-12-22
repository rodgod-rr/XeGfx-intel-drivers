// The boot guard's count in NVRAM (xeintelfb-starts), apart from the kernel so that g15/teste_guarda.cpp can run it.
// Low 7 bits: starts in a row that did not last 120 s; two of them turn the framebuffer off. Bit 7: the one automatic
// retry was used. A boot with the framebuffer off that lasts 120 s allows that retry, so two short boots (a restart right
// after login is enough) no longer turn it off for good; if the retry fails too, it stays off until the count is cleared.
#pragma once
#define XIFB_GUARD_RETRY 0x80u
static inline bool xifbGuardOff(unsigned n) { return (n & 0x7fu) >= 2; }
static inline unsigned xifbGuardAfterStart(unsigned n) { const unsigned c = n & 0x7fu; return (n & XIFB_GUARD_RETRY) | (c < 0x7f ? c + 1 : c); }
static inline unsigned xifbGuardAfterQuietBoot(unsigned n) { return xifbGuardOff(n) && !(n & XIFB_GUARD_RETRY) ? (XIFB_GUARD_RETRY | 1u) : n; }
