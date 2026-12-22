// XeGfxRescue.efi: a tool for the OpenCore picker that keeps the XeGfx driver off, or lets it start again.
// It writes only the two NVRAM counts the driver's own boot guards read (xg_guard.h and xifb_guard.h in the XeGfx repository):
//   off: xegfx-boot-starts = 0x81 and xeintelfb-starts = 0x82, "failed, and the automatic retry was used", so both kexts decline
//   on:  both are deleted
// Load options "off" or "on"; with neither, it asks. No file is touched, and it returns to the picker.
typedef unsigned char u8; typedef unsigned short u16; typedef unsigned int u32; typedef unsigned long long u64;
#define FN(table, offset, type) (*(type *)((u8 *)(table) + (offset)))
#define NOT_FOUND 0x800000000000000eULL
typedef struct { u32 a; u16 b, c; u8 d[8]; } Guid;
typedef u64 (*Out)(void *, const u16 *); typedef u64 (*Key)(void *, u16 *); typedef u64 (*Stall)(u64); typedef u64 (*Handle)(void *, const Guid *, void **);
typedef u64 (*GetVar)(const u16 *, const Guid *, u32 *, u64 *, void *); typedef u64 (*SetVar)(const u16 *, const Guid *, u32, u64, const void *);

static const Guid apple = {0x7c436110, 0xab2a, 0x4bbb, {0xa8, 0x80, 0xfe, 0x41, 0x99, 0x5c, 0x9f, 0x82}};      // where macOS keeps unprefixed names
static const Guid loadedImage = {0x5b1b31a1, 0x9562, 0x11d2, {0x8e, 0x3f, 0x00, 0xa0, 0xc9, 0x69, 0x72, 0x3b}};

static void say(void *st, const u16 *s) { void *o = FN(st, 64, void *); FN(o, 8, Out)(o, s); }
// a key, or 0 after so many tenths of a second
static u16 waitKey(void *st, int tenths)
{
    void *in = FN(st, 48, void *), *bs = FN(st, 96, void *); u16 k[2];
    for (; tenths > 0; tenths--) { if (FN(in, 8, Key)(in, k) == 0) return k[1] ? k[1] : 0xffff; FN(bs, 248, Stall)(100000); }
    return 0;
}
// writes one count (0 deletes it) and reads it back
static int put(void *st, const u16 *name, u8 v)
{
    void *rt = FN(st, 88, void *); u8 now = 0; u64 size = 1; u32 attr = 0;
    u64 r = FN(rt, 88, SetVar)(name, &apple, 7, v ? 1 : 0, &v);
    if (r && !(v == 0 && r == NOT_FOUND)) return 0;
    r = FN(rt, 72, GetVar)(name, &apple, &attr, &size, &now);
    return v ? r == 0 && size == 1 && now == v : r == NOT_FOUND;
}
u64 efi_main(void *image, void *st)
{
    void *bs = FN(st, 96, void *), *li = 0; int want = 0;                 // 1 off, 2 on
    if (FN(bs, 152, Handle)(image, &loadedImage, &li) == 0 && li) {
        const u16 *p = FN(li, 56, const u16 *); u32 n = FN(li, 48, u32) / 2;
        for (u32 i = 0; p && i + 1 < n; i++) {
            if (i && p[i - 1] != ' ') continue;
            if (p[i] == 'o' && p[i + 1] == 'n' && (i + 2 >= n || p[i + 2] == 0 || p[i + 2] == ' ')) want = 2;
            if (p[i] == 'o' && p[i + 1] == 'f' && i + 2 < n && p[i + 2] == 'f' && (i + 3 >= n || p[i + 3] == 0 || p[i + 3] == ' ')) want = 1;
        }
    }
    say(st, L"\r\n  XeGfx rescue\r\n\r\n");
    if (!want) {
        say(st, L"  1  keep the XeGfx driver off\r\n  2  let it start again\r\n  any other key: change nothing\r\n\r\n");
        u16 k = waitKey(st, 600); want = k == '1' ? 1 : k == '2' ? 2 : 0;
    }
    if (want) {
        int a = put(st, L"xegfx-boot-starts", want == 1 ? 0x81 : 0), b = put(st, L"xeintelfb-starts", want == 1 ? 0x82 : 0);
        if (!a || !b) say(st, L"  FAILED: this firmware did not keep the setting. Use another EFI, without XeGfx.\r\n");
        else if (want == 1) say(st, L"  The XeGfx driver will stay OFF, until you turn it on again.\r\n  Now start macOS. Expect a slow desktop: the Intel GPU has no acceleration.\r\n");
        else say(st, L"  The XeGfx driver will start again with macOS.\r\n");
    } else say(st, L"  Nothing was changed.\r\n");
    say(st, L"\r\n  Press a key to go back.\r\n");
    waitKey(st, 200);
    return 0;
}
