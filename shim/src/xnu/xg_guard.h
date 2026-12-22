/*
 * The native start's count in NVRAM (xegfx-boot-starts), apart from the kernel so that g15/teste_guarda.cpp can run it.
 * Low 7 bits: starts nobody confirmed; one of them turns the native start off. Bit 7: the one automatic retry was used.
 * A boot that declined and stays up three minutes allows that retry; if the retry is not confirmed either, the native
 * start stays off until the count is cleared (g15/guarda.sh clears it once the desktop is confirmed).
 */
#pragma once
#define XG_GUARD_RETRY 0x80u
static inline bool xg_guard_off(unsigned n) { return (n & 0x7fu) != 0; }
static inline unsigned xg_guard_after_start(unsigned n) { return (n & XG_GUARD_RETRY) | 1u; }
static inline unsigned xg_guard_after_quiet_boot(unsigned n) { return xg_guard_off(n) && !(n & XG_GUARD_RETRY) ? XG_GUARD_RETRY : n; }
