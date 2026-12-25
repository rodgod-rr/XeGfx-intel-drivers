# Changelog

Versions are the kext's `CFBundleVersion`. "Booted" means the version ran on the test laptop (Legion 5 15IAX10, Arrow Lake iGPU `8086:7D67`); "built" means it compiled and has not been run. Prereleases with a binary: v0.0.27, v0.0.35, v0.0.36, v0.0.38, v0.0.45, v0.0.46 and v0.0.47.

## rodgod-rr 0.3.0 (Dell G15 5530, `8086:a78b`, macOS 26.7.3)

**After updating:** the shaders are compiled again, so the first start and the first use of each app can be slow. This is normal.

Compared with 0.2.1-2. In short: AMFI can stay on, a beta moves the built-in display to the NVIDIA GPU and back without a restart, memory no longer grows with every GPU submission, XeGfx starts by itself where it used
to give up after a minute, and the desktop and the apps use less CPU. **If you run v0.2.2-beta.1, update:** it can lose what a compute kernel writes to a shared surface.
A new `xe-live` file is not needed. If you already have one, its numbers stay in charge: delete it to get the defaults.

### New

- **AMFI can stay on: XeGfx Setup signs the driver with a key made on your Mac** ([#10](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/10)).
  It uses AMFIAnchor by b00t0x and rcodesign, both inside the app, and works on a test EFI. The app takes `amfi_get_out_of_my_way` out by itself, once AMFIAnchor accepts the key
  and every installed driver has a certificate. **Done from start to end on the G15, from a USB stick**: installed with the key, argument taken out, started with AMFI on, updated (the app
  chose the key by itself) and started again, with Metal and no refusal from AMFI. Not tested: other Macs, and an internal disk's EFI. A Credits tab names the projects inside the app.
- **Beta: on a laptop with a display mux, the built-in panel can be moved to the NVIDIA GPU and back while macOS runs; off by default** (`xegfxmux=1`).
  It works on the one laptop it was written on and **needs more testing**, on other laptops above all; 0.3.1 is meant to bring the tests that are missing.
  `sudo /Library/XeGfx-G15/xegfx-mux nvidia` moves the panel and asks for a number shown on the screen: without it, or if the NVIDIA GPU shows nothing for 20 seconds,
  the panel comes back by itself. `intel` brings it back, `status` says where it is, and a restart always begins on the Intel GPU.
  **The NVIDIA side needs NullMoth kexts that can take the panel after the start.** The official 3.4.1 cannot, so this release brings two of them, `NVRM` and `NVRMFB`, changed by us from 3.4.1
  (folder `nullmoth-mux`, with their licence). `instalar.sh mux` puts them in place of the official ones and keeps a copy; `instalar.sh mux-voltar` brings that back. They are not made or
  supported by NullMoth. Boot arguments: `nvfbmuxpanel=1 nvrmmux=1 nvrmacpibl=1`. Without them these kexts should act as 3.4.1 does: that is our reading of the code, and one start on the G15 without them had Metal on both GPUs and no new error. One difference:
  values given in `nvregdwords` now take effect (3.4.1 reads them all as 0).
  The mux moves through the ACPI methods NVIDIA defines (`MXDS`, `MXDM`), only in hybrid mode and only with the Intel picture stopped. The firmware's own GPU setting is only read,
  never changed, and older laptops where `MXDS` means the opposite are left alone.
  Tested on a Dell G15 5530 with a NullMoth of our own: picture, brightness, 120 Hz, video, screen recording, a game, a TV next to the panel, display sleep, sleep with the lid
  closed (PC10 99 %), and a restart from the NVIDIA side. Not tested enough: sleep with an external monitor connected, and long use. Not tried: any other laptop.
  In early versions the picture sometimes froze on the way back to the Intel GPU, and changing the refresh rate freed it; not seen again since self refresh waits for macOS's first frames.
- **XeGfx Setup: a Mux Switch tab**, for laptops with an Intel and an NVIDIA GPU. It says what is missing, installs the two kexts, and has a button that turns the mux on and off. After the change it asks,
  on the built-in display, whether to stay; without an answer in 30 seconds the display goes back to the Intel GPU. The same tab can show the NVIDIA GPU in the menu bar: core, memory and video
  usage, or **GC6** while it sleeps in GC6 (the official NullMoth 3.4.1 does not have it), with its own layout and colours. Reading them does not wake the GPU.
- **Coming in 0.3.1: GC6 for the NVIDIA GPU, so that it powers down when no app uses it. It is in tests and not part of 0.3.0.** It works on the Dell G15 5530, with kexts
  written for that laptop. The two NullMoth kexts of this release already carry the code, but it is off: please do not turn it on by hand yet. What is missing is to try it without those
  laptop-specific kexts and on other laptops.
- **Brightness of OLED panels, over the display cable; off by default** (`xeintelfbaux=1`). A panel without a PWM signal had no brightness control and macOS took it for an external
  display. The driver can now set its level over the AUX channel, in Intel's way (nits, up to what the panel's EDID gives for a full screen) or VESA's, whichever the panel has, and tells it
  everything again after a sleep that cut its power. Worked out by @itspavankumar on an ASUS VivoBook with a Samsung OLED (issue 13), who sent the first version; rewritten here so that each write
  finds the channel awake, nothing is written to a panel without power, and a test with a model of the panel covers it. **This version has not run on an OLED panel yet.**
- **An app can ask for the Intel GPU by its ID when it opens a video session** (VideoToolbox's preferred and required GPU, for decoding and for encoding).
  Before, asking for a GPU either failed or was ignored. On the G15 a decode session asked for by ID opened on the Intel GPU.
- **App: IntelHybridCores 0.5.2** in place of 0.5.1. A stick that already has an older one gets the new one, and undo brings the old one back. The monitor names LP-E cores (Panther Lake, with `-hclpe`).
- **CpuTopologyRebuild: the app and the guides now say to use IntelHybridCores in its place** ([#7](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/7)).

### Sleep

- **DC9 during system sleep on Alder/Raptor Lake-P, U, H and N (display 13), for testing; off by default** ([#9](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/9)).
  A Latitude 7430 (`46a8`) sleeps with the panel off but stops at PC8, as the test laptop did while its display had no DC state to enter. DC9 was limited
  to display 12; display 13 now has its own sequence, in i915's order: four DBUF slices, the CDCLK PLL, then the wells of pipes D to A, 2 and 1, and
  back. It needs `debug.xefb_power` 229376 (panel off, reference clock, DC9). It does nothing in a sleep where another pipe runs. **It works on a Latitude 7430**
  (`46a8`, on battery): in two sleeps of 10 minutes the package was in PC10 for 98 and 99 % of the time, the chipset reached SLP_S0 for almost all of it, and the picture came back both times. Not tried there: a whole night, AC power,
  external screens. It also runs on an ASUS ROG with `46a6` ([#6](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/6), on AC): in two sleeps of 6 minutes the display wells were off and the picture came back, but something else keeps that
  laptop's package at PC2. Display 12 is unchanged.
- **The GPU can be taken down before a sleep and brought up after it, as Linux does; off by default** (`xegfxpm=1`, or `debug.xegfx_pm=1` while awake).
  Until now macOS never told the driver about a sleep. After one that cuts the GPU's power (S3) its firmware and settings were gone, and after a deep idle the desktop could
  use the GPU before it was back; either way it was lost until a restart (issues 6 and 15). With this on, the driver waits for the GPU to finish, stops its firmware and
  interrupts, holds back whoever wants to use it, and on the way up waits for the GPU to answer, puts back the memory map if it was lost, resets it and loads the firmware again.
  `debug.xegfx_pm_test` does the whole way while awake (2: with the GPU reset in between), `debug.xegfx_pm_info` tells how it went.
  Run awake on the G15 (UHD, display 12) with a program checking its own sums on the GPU: six times down and up, three of them with the GPU reset in between, 19807 submissions,
  no error and no wrong number or pixel; about 150 ms down (mostly the wait for i915's last reference) and 5 ms up. Then one real sleep (Deep Idle with S0ixStandby and DC9, 261 s): 7 ms down, 4 ms up,
  PC10 99 %, picture and GPU fine. Later 15 and 6 minutes with macOS waking by itself for maintenance in between, the case that loses the GPU in issue 6: GPU fine, 56 of 56 test images right.
  **Not tried on a machine whose sleep cuts the GPU's power (S3)**, nor with hibernation.
- **`xegfxpm=2`: the same, and the GPU's PCI function goes to D3 for the sleep, as Linux leaves it; off by default** (or `debug.xegfx_pm=2` while awake).
  Until now it stayed in D0 even with the GPU and the display core down. macOS is asked for it only once both have gone down without an error (needs `-xefbsleep`
  and DC9 in `xeintelfbpower`), and has the device back in D0 before either comes up. It worked in two sleeps on the test laptop, with a maintenance wake in between,
  but its chipset still does not reach SLP_S0, so the GPU is not what holds it back there; nothing gained is known yet.

### Fixed

- **Native start: no more giving up after 60 seconds.** The driver turned the display pipe on only if WindowServer opened the display within a minute.
  When it came later, the pipe stayed off for the whole boot and every WindowServer aborted after 10 seconds ("Failed to create MetalDevice"), which
  looked like a hang at the Apple logo ([#6](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/6)). It now waits up to 30 minutes. Booted on the G15, where
  WindowServer comes in time anyway. On the laptop with the problem (`46a6`) the owner reports one clean start of v0.2.2-beta.1, the first one composed
  by the GPU without starting it by hand, and no abort. Square window shadows and stepped edges on windows being minimized are gone there too.
- **GPU hang after switching to the native size ([#6](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/6)).** The driver kept its own memory
  clear of the screen image by the size of the current mode. Started by hand in a smaller size (1920x1200 on a 2560x1600 panel), it reserved 1200
  lines only; the native size then drew over the memory after them. It now reserves the whole panel. Checked against simulated registers
  and booted on the G15 in its native size; a start in a smaller size is not tested yet.
- **A boot where XeGfx keeps itself off now shows a picture.** After a start that nobody confirmed, XeGfx declines the next one, but our display driver came up all the same, and on a
  laptop with a second GPU WindowServer waited for a display pipe that never came: the Mac stayed at the Apple logo (seen twice on the G15). The display driver now declines too, and
  Apple's basic framebuffer drives the panel for that boot, without brightness keys. The boot after it tries again, as before. Not seen in a boot yet.
- **A confirmed native start is now written to NVRAM as zero, and at once**. It was deleted before, and a deletion only reaches the chip with a clean
  shutdown: after a power cut the next boot could leave the driver off, without Metal.
- **GarageBand and other apps that may open any file ([#8](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/8)).** The sandbox let GarageBand open
  `/dev/dri/renderD128` and then refused every ioctl on it, so the driver found no Intel GPU: with no other GPU the app closed at launch. libdrm now
  tests the descriptor and, if it is refused, opens the GPU through IOKit, as it already did for other sandboxed apps. GarageBand 10.4.15 now opens the
  Intel GPU on macOS 26.7.3; not yet run on macOS 15 or on a Mac with no second GPU.
- **GPU submissions no longer leave kernel memory behind** (from [WTLIntelGfx #59](https://github.com/watchthelight-labs/WTLIntelGfx/pull/59)).
  Every request made an XNU thread call for its watchdog timer and nothing freed it: 8,000 submissions left 8,300 to 9,900 blocks of 128 bytes on the
  test laptop (`g15/medir/vazamento.sh`). All timers now share one sorted queue and one thread call. On the
  same laptop 8,000 submissions now leave 140 to 360 blocks, about what the idle system changes by itself.
- **The thread table empties itself** (from [WTLIntelGfx #60](https://github.com/watchthelight-labs/WTLIntelGfx/pull/60)). It had 4,096 entries that were
  never given back, and a full table was a panic. A thread now has an entry only while it is inside the driver; this fork's own ways in (sandboxed apps,
  the zero-copy screen, clock and usage) do the same. `debug.xegfx_threads` shows how many are in use: 54 on the test laptop
  before and after 24,000 submissions; the old table had grown to 612 in 28 minutes.
- **A shader function could stay missing for good.** The first time a library is seen, its functions are listed in a record on disk. If one of them
  could not be read at that moment, the incomplete record was kept, and in every later process that function did not exist: its draws came out with
  no fragment shader, or an app could not find its kernel. Incomplete records are no longer stored, and the old ones are ignored. Found on the test bench; no
  report is known to come from it.
- **With two GPUs, a window the other GPU drew is no longer shown as it was before.** NullMoth keeps what the NVIDIA GPU draws into a shared surface in that GPU's memory and only marks the
  surface; its pages get it when the CPU locks it. This driver took the pages as always up to date, so a glass panel could lose its shape once the display was back on the Intel GPU, and
  an old copy could come back over a newer drawing. Now a surface the other GPU has held is brought up to date once per change before it is read or written, after waiting up to 10 ms
  for the other GPU to finish. With two processes, one on each GPU, 400 wrong reads in 400 became 1 or 2, mostly the first one while the NVIDIA GPU was waking. Always on; nothing changes with one GPU.
- **Command-line tools no longer get two different HEVC encoders.** A tool that does not use Metal got Apple's encoder in its first session and the Intel GPU's
  from the second on (seen on the G15); ffmpeg takes the headers from one session and the pictures from another, so its file could be unreadable. Such a
  tool now keeps Apple's encoders. Apps are not affected. On the G15 three sessions in a row all got Apple's encoder.
- **A kernel's writes to a shared surface no longer get lost.** When an app read a surface first and a compute kernel wrote it through a new texture within
  1.5 s (or at once, when the first texture was still alive), the write went nowhere. The texture kept for the next frame, new in v0.2.2-beta.1, made it
  likely, so **v0.2.2-beta.1 has this fault**; `xe-live` without bit 2097152 avoids most of it there. Found by reading the code; `g15/medir/guardar.m` shows it (10 of 14 cases before, none now).
- **Display 13 (Alder Lake-P, Raptor Lake-P): the panel's linearization table is written whole.** It has 129 entries there and the driver wrote 33, as on display 12,
  so the rest of the curve was whatever the hardware held. Seen when macOS gives the pipe a linearization, that is, with a colour profile that needs one. Found by @rodrigosalesf (issue 14).
- **A process that ends while it waits for the GPU can end**. The waits that look only at `signal_pending()` never saw a signal: the process slept on, or
  kept a core busy, until the GPU answered. Not seen on the test laptop; the wait loop is tested outside the kernel (`shim/tests/t_signal_pending.c`).
- **Four fixes in Mesa.** Three come from Mesa itself after our version: drawing to new targets with the same shader could keep the old map of outputs; shaders that need
  1 and 2 KB of scratch memory shared one buffer, too small for the second (a hang on Tiger Lake); the compiler could write past a block of its own.
  The fourth follows Intel's manual: a multisampled target of 8 or 16 bits per sample is no longer cleared the fast way, which can hang. The images of the test scenes are the same as before.
- **Five small fixes from Linux in the kernel driver**: a buffer's record is freed only after nobody can still be reading it (a rare use after free under many binds);
  two error paths of a submission; an answer from the GPU's firmware about a context that did not ask for one; and a leak when memory runs out while a buffer gets its pages.
- **Smaller fixes from the same pull requests and #55**: destroying a GPU sync object twice no longer panics, a spinlock is free before its owner can be
  switched out, a wakeup sent while another waiter times out is not lost, a wait that signals may interrupt uses XNU's value for it, and an ioctl
  by number checks its owner under the lock that takes the file.
- Smaller fixes: the `xe-live` file is read again when it is caught half written; the panel's tiled surfaces are followed through more than 16 display mode
  changes; with the vblank wait turned off a tiled frame is copied as such.

### Faster, on by default

- **Constant tables read as one block (switch 512, on by default for WindowServer).** Metal shaders read their constants through a pointer, a field at a time and
  often in different branches; on this GPU, which has no LSC, each field was a memory access per pixel. A new Mesa step (`intel_nir_merge_constant_tables`)
  joins the reads that share a uniform pointer into block reads of up to 64 bytes. QuartzCore's video colour conversion goes from 41 accesses to 9 per
  pixel and, in a bench, from 3.25 ms to 0.95 ms per pass, with identical pixels in nine colour combinations. Other CoreAnimation shaders change little.
  On the G15, with a 1440p YouTube video playing, WindowServer's GPU work fell by about 13 % (342 to 297 million cycles per second); window and
  fullscreen animations did not change.
- **Window textures are kept for 1.5 s and used again (`xe-live` bit 2097152, now on by default).** During animations WindowServer wraps the same
  window surfaces in new textures again and again, and each wrap was a new GPU object whose pages had to be held from scratch: about 340 MB per
  opening of Mission Control on the G15, for some 41 MB of windows. The last 24 textures (256 MB at most, per process) now stay for 1.5 s after their last use. On the G15 with
  Mission Control: 90 % fewer new objects, 93 % less memory held, 83 % less time finding the memory of a submission and 29 % less WindowServer CPU per submission; in full
  screen the memory held falls by about 90 %, and frames per second are about the same. A test with three threads wrote, drew and replaced 90 surfaces
  and read no old content. If a `xe-live` file already exists its number decides: delete the file to get the new defaults.
- **App memory held in blocks (on by default).** Memory an app shares with the GPU was registered page
  by page: on the G15, opening Mission Control, about 520 pages and 300 us of every GPU submission. Now contiguous pages are one
  entry, and the rest is done in batches with one lock and no allocation per page. On the G15 a page costs 0.13 us
  instead of 0.34, and finding the memory of a submission takes 45 % less CPU with Mission Control and 37 % less in full screen; frames per second
  did not change there. No contiguous pages were found, so all of it comes from the batches. Tested outside the kernel with threads holding and releasing
  overlapping ranges in both modes (address, undefined-behaviour and thread sanitizers). `debug.xegfx_pages` also counts the contiguous stretches (`hold_segs`). To turn it off: `sudo sysctl debug.xegfx_hold_block=0`, or the boot-arg `-xegfxnoholdblock`.
- **Apps spend less CPU on every frame**. The memory of the command lists is mapped once and kept, as WindowServer already did, instead of being mapped and
  unmapped for each list: 15 kernel calls less per frame and 13 % less CPU in the CoreAnimation test (4.3 -> 3.7 ms per frame), same images.
- **Two kernel calls less for every submission**. The kernel now says with the wait itself that the work ended without an error, so Mesa
  asks for the reset statistics only when it did not (and once a second), and the fences of finished submissions are used again, 16 reset at a time. A small
  submission costs 12 % less CPU (90.9 -> 79.8 us); a simulated GPU failure is still reported by the wait that meets it. The second number of `xe-live`
  with 64 goes back to the old way.
- **One CPU mapping per memory slab (second number in `xe-live`, bit 1, on by default for WindowServer).** Mesa mapped and unmapped the memory of every batch buffer, in every frame. On
  macOS each of those is a call into the kernel. The slab is now mapped once and its pieces point into it. In a CoreAnimation bench the CPU time per
  frame fell from about 4.0 to 3.7 ms, with identical pixels. On the G15 with a video playing, WindowServer uses
  about 5 % less CPU per composition (few samples).
- **Faster shader pipeline creation.** A CoreAnimation pipeline whose code is already cached takes about 2.5 ms instead of 17: two scans of the
  whole module are gone, and the lowered module is kept on disk (`NVMTL_LOWERCACHE_OFF=1` turns that off). Same images in every test.
- **The first drawing of each app after a restart no longer stalls for half a second.** The driver keeps the checksum of each Metal library so as not to read it whole again, but the note held the
  disk's number, which macOS gives anew at each boot. Every app then summed QuartzCore's 160 MB again: 0.47 to 0.74 s in the first window animation, against 0.02 with the note. It now holds the
  volume's UUID. Tried on the bench with a volume that came back under another number: 474 ms before, 124 after. Each app still does it once after this update.

### Faster, off by default

The G15 has used most of these for one or two days, and they changed no image in our tests. They are off because no other laptop has run them. Most live in one file, `/Library/GPUBundles/nvmtl-xe/xe-live`: its second number is the
sum of the values below. This turns on everything the G15 uses, except the tiled screen, which has only been tested on display 12. Restart after it:

```
echo "1981833728 64387" | sudo tee /Library/GPUBundles/nvmtl-xe/xe-live
```

`sudo rm /Library/GPUBundles/nvmtl-xe/xe-live` goes back to the defaults.

| Value | What it does |
|---|---|
| 1 | One CPU mapping per memory slab in WindowServer. On without the file; keep it in the sum |
| 2 | No generic CoreAnimation shaders |
| 4 | The screen painted in a tiled image during animations. No net gain in WindowServer: leave it out |
| 8 | The display's own surfaces in X tiles. Tested on display 12 only |
| 128 | Small tables that grow, in apps: less memory and a faster first use |
| 256 | App windows cost less GPU while they are resized |
| 512, 1024 | The GPU's clock follows short loads: 512 in WindowServer, 1024 in apps. The G15 uses 512 |
| 2048, 4096 | Faster copies by a compute program: buffers, tiled images |
| 8192 | An app's own window drawn in tiles first |
| 16384 | Lighter barriers in Mesa |
| 32768 | An app does not wait for the GPU at each update of its window |
| `xegfxboost=1` | A boot argument: keeps the GPU clock up during window animations |

- **App windows cost the GPU about half as much while they are resized; off by default** (bit 256 of the second number in `xe-live`).
  Core Animation's shaders declare the window they draw into as something they also read, and mostly never read it. The driver took the declaration
  as a read: it copied the whole window, waited before each draw, and painted the background twice. Now it looks in the shader for what the result can
  really depend on, copies the window only for a draw that samples it, and leaves out what a later fill hides. A shader it cannot follow is treated as before.
  On a UHD (16 EU, 700 MHz), GPU time for each step of a resize: an empty window from 3.9-4.4 ms to 1.8-2.5, a window full of text from 4.4 to 2.8.
- **An app no longer has to wait for the GPU at each update of its window; off by default** (32768 of the second number in `xe-live`, re-read while running).
  Nothing in the kernel makes WindowServer wait for what an app is still drawing, so every app waited for its own drawing, twice, before handing the window over. With this, WindowServer
  waits for the windows it is about to read, and only when they are not ready; the app goes on to its next frame. Only for layers CoreAnimation draws itself, whose last updates took under 6 ms,
  and while WindowServer says that it waits. An app that reads its own layer with the CPU (`renderInContext:`) still waits. On the bench (UHD, 16 EU): an app stays 0.5 to 0.8 ms in a submit
  instead of 3.2, and drawing a layer takes 1.0 ms instead of 3.5. Two processes, one drawing and one checking every pixel: no wrong frame in 400, against 57 in 60 without the wait.
  On the G15 at 120 Hz, a window full of text, on and off three times each in the same start: growing went from 51 to 58 frames/s, a steady resize from 79 to 87, shrinking from 79 to 82,
  and in the steady resize 66 % of the frames stayed a single refresh instead of 49. No frame lost. At 60 Hz nothing changes: the display is the limit there.
- **An app's first use of the GPU costs less than half as much; off by default** ( add 128 to the second number of `xe-live`).
  Every app that drew with the Intel GPU made its tables at full size and wrote all of them, and read QuartzCore's whole 160 MB shader library into its own memory.
  Now the tables start small and grow, and a library on the read-only system volume is mapped. On the G15 a small Metal program starts in 107-119 ms instead of
  211-250 and holds 54 MB instead of 192. A CoreAnimation window holds 117 MB instead of 408, and its first zoom, which stopped for 0.82-0.85 s, now runs in 0.33-0.35 s.
  Same images in the test programs, and in daily use on the G15 since December 23. Searching a shader's text for function tables is also faster, always.
- **`xegfxboost=1` keeps the GPU clock up during window animations; off by default**. The GuC leaves the clock near 700 MHz for work that
  comes in short bursts. The floor that `debug.xeaccel_boost` already had can now be turned on at boot, and can stop for a load that stays late, such as a
  video. On the G15 (AC power, a text window changing size) the app made 68 to 70 steps a second instead of 50 to 51, the same as with the clock fixed at 1450 MHz,
  and the display got 77 to 80 frames a second instead of 59. With a 30 fps video the
  clock goes up two times a second for single late frames; the GPU itself used 0.4 to 0.5 W with it and 0.4 W without (AC power). The cost on battery is not measured yet.
- **The GPU's clock can follow short loads; off by default** (512 of the second number in `xe-live` for WindowServer, 1024 for the apps; read when each starts).
  An animation at 120 Hz keeps the GPU about half busy at 700 MHz, and its firmware sees no reason to go faster. Mesa has a hint for that, which a mistake
  in Mesa kept from working with i915; it is fixed here. On a UHD (16 EU), a load that took 5.10 ms of every 8.33 takes 2.46, for about 0.4 W more; one of 3.43 ms takes 2.40.
  Below about 30 % of load nothing changes. With WindowServer on the G15 it raises the clock from about 730 to 1160 MHz and minimizing from about 55 to 70 steps/s; together with the driver's own
  boost for late frames (`xegfxboost`) it adds nothing clear, so one of the two is enough. Not measured with video or on battery.
- **Faster copies, by a small compute program; off by default** (second number in `xe-live`, every process, read when it starts, by WindowServer at any time: 2048 for buffer to buffer, 4096 for
  a tiled image to a window's memory or to a buffer). Mesa makes these copies by drawing into linear memory, which this GPU does slowly. On a UHD (16 EU) at 1450 MHz: 64 KB
  from 19.6 to 9.9 us, 16 MB and up from 11 to 23 GB/s; a full-screen window drawn once and shown, 1920x1080, from 2.55 to 1.72 ms, one of 1336x851 from 1.43 to 0.97.
  Below 4 KB or 200x150 the old way stays. Every byte compared with the old way in 50 windows, 11 buffer copies and 126 copies asked by an app.
  In real use the gain does not show: on the same G15 and the same start, leaving full screen went from 111 to 114 frames/s, and entering it and a window that grows or shrinks stayed the same.
- **An app's own window drawn in tiles first, as WindowServer's already is; off by default** (8192 of the same number). It pays with 4096 on:
  with both and the barriers below, a window of 1339x851 drawn once takes 0.84 ms of GPU instead of 1.61, one of 641x403 0.22 instead of 0.39.
- **Lighter barriers in Mesa; off by default** (16384 of the same number). A barrier no longer throws away the shaders' cache and the table of the colour compression, which only change
  between submits. Mesa did the same after our version. 1 % less GPU time in a scene like the desktop's (6.70 to 6.63 ms).
- **WindowServer can draw the display's own surfaces in X tiles** (off by default; bit 8 of the second number in `xe-live`, read again while it runs).
  WindowServer keeps one texture per panel surface, so each surface is put in the other layout once, in place, when nothing uses it, and the texture
  changes image; turning the bit off puts it back in rows. On the bench a composited pixel goes from 0.75-0.84 ns to 0.21-0.40 and every image is identical,
  also in 30 random sequences with 666 layout changes in the middle. In WindowServer (i5-13450HX, 1920x1080 at
  60 Hz, GPU clock held, 9 rounds each way, `g15/ab-tela-blocos.sh medir`) the GPU draws 25% less time per entry into full screen (287 ms to 214) and
  12% less leaving it (288 to 253); the frame rate stays the same (54 to 55 and 58). 2640 frames were scanned out tiled, none copied, none lost. One sleep of three minutes
  with the switch on came back with a normal picture. In daily use on the G15 since December 23.
- **The display can scan out X-tiled frames** (off by default). The GPU writes a composited pixel into
  X tiles in 0.20 to 0.37 ns, against 0.79 into the linear surface used today (bench, i5-13450HX). XeGfxIntelFB now switches plane 1 between the two
  layouts frame by frame, XeGfxAccel keeps which panel surfaces are tiled and turns such a frame back into rows when it has to copy it.
  `debug.xeaccel_flip_test=17` shows a tiled copy of one frame for 5 seconds (`g15/tela-blocos-teste.sh`). On the test laptop's
  panel (i5-13450HX) that frame was shown and the display went back without an error.
- **Generic CoreAnimation shaders can be turned off** (off by default; bit 2 of the second number in `xe-live`, read when WindowServer starts).
  The first frames of a new effect use a very large generic shader: two passes of the first full-screen exit after a boot took 138 and 84 ms, and
  1.7 ms once specialised. With the switch the specialised shader is made at once. After an update that empties the shader cache, the first use of an
  effect can take longer.
- **The screen painted in a tiled image during animations** (off by default; bit 4 of the second number in `xe-live`, read again while WindowServer
  runs). The display surface is linear, and a frame of a window animation paints it in 5 to 10 passes. With the switch, those passes and the blurs
  that read them share one tiled image, and only the area that changed is copied back. On the bench, frames of this kind take 40 to 60% less time and
  every image is identical, also with random mixes of reads, blits and clears in the middle. It is used only while recent frames would have gained,
  since a frame with a single pass costs more this way. First run in WindowServer: it entered only 46 of 1495 frames, because WindowServer reads the
  screen inside the pass that paints it, and that read needed the surface itself. That read now uses the tiled image as well (a bench frame of this
  kind: 6 ms of GPU time down to 2, identical image). Run again in WindowServer: used in 534 of 1825 frames, no net gain
  (7% less GPU time entering full screen, 8% more leaving, the same frame rate), so it stays off.

### Display quality, off by default

- **The pipe can round and keep precision as Linux sets it; off by default** (`debug.xefb_pipe_misc=1`, or `xeintelfbpipemisc=1` in the boot arguments; display 12 and 13).
  Firmware leaves truncation and the full precision of the pipe off, and Linux always turns them on for a desktop. The depth and the dither chosen for the panel are not touched.
  For banding in gradients, mostly on panels of 6 bits; also from issue 14. Not compared on a panel yet.

### Not tested

- Everything above was measured on one laptop, a Dell G15 5530 (display 12, 16 EU), unless the entry names another. On other GPUs only what their owners reported is known.
- macOS 15 has not been tried with this version.

## rodgod-rr 0.2.1-2, memoji fix (Dell G15 5530, `8086:a78b`, macOS 26.7.3)

**After updating:** the shaders are compiled again, so the first start and the first use of each app can be slow. This is normal.

- **Memoji thumbnails without a head.** In the Memoji editor of macOS 26, many thumbnails showed only eyes, mouth and hair. The plugin came from
  the NVIDIA driver and kept two copies of every Managed buffer, one for the CPU and one for the GPU, joined by the ranges an app reports as
  changed. Apple's VFX does not report the 64 bytes that place each mesh. That usually went unseen, because our upload covers everything between the first and the last
  change; when another submission split that range, the GPU read zeros and the mesh was gone. The Intel GPU has no memory of its own, so a Managed buffer is
  now a single copy, as Shared ones already were. In a bench on the G15 (`g15/medir/memoji-miniaturas.m`): 25 of 48 thumbnails without a head
  before, 0 of 58 after; and in an avatar edited step by step, 48 of 52 previews differed from a fresh drawing before, 0 of 57 after. Seven other image benches
  give the same pictures, and a composition bench runs at the same speed. Apps with this kind of buffer also skip a copy and use less memory; not measured.
  To go back to two copies: `NVMTL_MANAGED_SYSMEM=0`, or bit 32768 in `xe-live`.
- XeGfx Setup accepts versions like 0.2.1-2. **The app from 0.2.1 does not**: it says that GitHub's answer was not as expected. Download the new app once.

## rodgod-rr 0.2.1 (Dell G15 5530, `8086:a78b`, macOS 26.7.3)

**After updating:** the shaders are compiled again, so the first start and the first use of each app can be slow. This is normal.

0.2.0 was withdrawn the day it came out: it had everything below but the second Memoji fix (expressions and hair layers).

- **XeGfx Setup, an app** ([guide](docs/APP.md), source in `app/`). It names the real CPU and GPU, says what suits them, diagnoses the setup, installs
  and updates the driver, prepares a test EFI on a USB stick (XeGfx, IntelHybridCores, other kexts, boot arguments) and makes a rescue stick with
  "turn off" and "turn on again" entries in the OpenCore menu. It also monitors CPU, GPUs and memory, in a window and in the menu bar. English and
  Portuguese. Run on the G15 only. On it, the app made a rescue stick and installed 0.2.0, which started and runs. Starting from a stick made by the app has not been tried.

- **Human Memoji crash on macOS 15** ([#2](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/2)). SceneKit's wrap deformer, which
  fits hair and accessories to a head, reads its weights as `ushort2Normalized`. The translator refused every 8- and 16-bit format in a compute
  stage-in but one, so the pipeline was not made and SceneKit divided by its zero width. All 32 of them are accepted now, at any
  stride that keeps the components aligned. On the G15's GPU: 1 of 96 format tests right before, 96 of 96 after; SceneKit's four wrap kernels failed
  before and build now. The Memoji itself on macOS 15 has not been run: the G15 has macOS 26, which draws Memoji another way.
- **Facial expressions and hair layers in SceneKit** (#2). A compute stage-in took 16 attributes; Metal has 31, and SceneKit gives a morph's
  normals, and the relative wrap deformer's weights, the ones from 16 on. The normals were read at the wrong place, which lit a changed face
  wrong, and a mesh laid over another with relative wrapping vanished. In a SceneKit bench on the G15 the expression now
  matches its reference exactly (45,087 bytes differed before) and the layer is drawn, at most 1 of 255 from its reference.
- **GPU usage for activity monitors (issue 7).** `PerformanceStatistics` has `Device Utilization %`, `Renderer Utilization %` and
  `GPU Video Engine Utilization %`, from the GuC's engine busy time; `sysctl debug.xegfx_busy` has the raw counters. There is no separate
  tiler figure. It takes the place of a timer inherited from the NVIDIA driver, which read an NVIDIA temperature register on the Intel GPU
  four times a second. Runs on the G15; both sources agree.
- The installer leaves the version in `/Library/XeGfx-G15/VERSAO`, and a release says its own number there (`git describe` still named the one before).
- **Mapping a very large buffer no longer needs contiguous memory.** The two tables that describe the pages were asked from the kernel as
  physically contiguous blocks (57 pages for a 547 MB buffer) and could be refused when memory was fragmented. The app then got no buffer.
  Geekbench Metal met this about 45 s before both GPU resets seen on 0.1.6; that it causes the reset is not proven. With this change
  Geekbench Metal ran to the end on the G15 (one run, no GPU reset).
- **Smaller resolutions on Alder Lake-P/H and Raptor Lake-P/H are fixed** ([#6](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/6)).
  The display ran out of data while it enlarged the picture. The switch from 0.1.6, `debug.xefb_scaler_fix`, is now on by default there (7),
  confirmed by the reporter on a ROG Zephyrus M16 (`46a6`). The two pipe settings are also written again after display sleep, which has not run on that hardware.
  `debug.xefb_scaler_fix=0` or the boot-arg `xeintelfbscalerfix=0` turns it off.

- **Render passes flush only the caches they used (switch, off by default).** Every pass began and ended with
  a full flush and invalidation of all the GPU's caches, which costs little on NVIDIA and more on Intel. While a command buffer does nothing
  but passes, they now ask only for what passes need; any compute, copy or draw that may write memory still gets the full one. In a bench that
  copies WindowServer's work: full flushes 51 → 5 a frame, full invalidations 55 → 8, GPU time about 2 % lower (four runs, the switch changed
  every frame). Pictures are the same in six benches, and a control without the waits does differ. On the
  real desktop (window animations, two runs each way) it brought no gain: every average was slightly lower with it on, within the variation
  between runs. No frame was lost. xe-live bit 1048576.

## rodgod-rr 0.1.6 (Dell G15 5530, `8086:a78b`, macOS 26.7.3)

**After updating:** the shaders are compiled again, so the first start and the first use of each app can be slow. This is normal.

Tested on the G15 on 2026-12-22, with NullMoth's NVIDIA driver loaded beside it. Where something was not tested, the entry says so.

**Seven switches that make the desktop cheaper are now on by default** (the entries marked "switch" below). They were used together on the
G15 for part of one day, with no wrong picture and no lost frame, and on no other GPU. If you see black or missing parts, this turns all seven off at
once, without a restart: `echo 0 | sudo tee /Library/GPUBundles/nvmtl-xe/xe-live`. Deleting that file turns them on again. If it exists, the
number in it is used as it is; 1979736064 is all seven. The same ten benches give the same pictures with the seven on and off.

- **One unconfirmed start no longer keeps XeGfx off for good.** After a native start that was never confirmed, every later boot declined,
  and running the stages by hand counted as one more unconfirmed start. A declined boot that stays up 3 minutes now lets the next one try
  again, once, and a start by hand is not counted. The count was run through 8 sequences of boots outside the kernel; the retry itself has not
  run on a Mac yet.
- **Missing and flickering blocks in Steam and other apps that draw through OpenGL.** A buffer that a shader indexes with values read from
  memory was replaced by an empty one unless it started at a multiple of 16 bytes, NVIDIA's limit. Apple's OpenGL rebuilds the index list
  of each draw that way, so whole draws disappeared. On Intel such a buffer can now start at any byte. In Chromium 126 on OpenGL, the version
  Steam uses, a page of 32 drawings had 7 to 10 missing in every photo and now has none, and the Steam store with a video preview open while
  scrolling is clean. In a bench of 1, 2, 4, 8 and 16-byte elements, 110 of 140 buffer positions gave wrong data before, 0 now. Confirmed
  in Steam itself on the G15. The same limit kept a Memoji preview on its default shape: in a bench on the G15 eight changes of head shape
  gave eight identical pictures with the old limit and follow the change with the fix (3 of 3 runs each). Not yet confirmed on `9a49`.
- **Core ML and Vision can stay on the Intel GPU** (off by default: the file `/Library/GPUBundles/nvmtl-xe/ml-on-intel`; apps read it when
  they start). With a second GPU, Apple's `MPSGetPreferredDevice` always takes the one that is not low-power, so the models woke the NVIDIA
  GPU even when the app asked for Intel. Checked with the real function on the G15: with the switch it returns the Intel GPU, and apps still
  read it as low-power. A text page takes about 4 s there, against 1 s on the RTX 4050.
- **Vision text recognition: random wrong readings not seen again.** 26 document pages with the models really on the Intel GPU gave the same
  answer every time for each page (it was 14 bad pages in 72 in 0.1.0). One page still reads 47 of 69 words, 51 on the RTX.
- **Installer: Apple kexts outside `/Library/Extensions` stay in the auxiliary collection** (issue 5, `com.apple.nke.rvi`). Every kext of the
  collection in use that lives elsewhere is now passed to `kmutil` by path. Checked by building collections on the G15; not on a machine
  that has that kext. The installer also keeps the `xe-live` switches when it updates.
- **The display driver no longer stays off for good after two short starts** (issue #3). Two starts in a row that ended before 2 minutes kept
  XeGfxIntelFB off until NVRAM was cleared by hand, and XeGfx then counted a failed start of its own. Now a boot with it off that stays
  up 2 minutes (3 for XeGfx's own count) allows one more try at the next boot; a failed try keeps it off. The counting was tested outside the
  kernel (`g15/teste_guarda.cpp`); the recovery has not been run on a Mac.
- **Test switch for smaller resolutions on Alder Lake-P/H** (issue #6), off by default and not run on that hardware: `debug.xefb_scaler_fix`
  (or the boot-arg `xeintelfbscalerfix=<n>`) makes, while the picture is enlarged, up to three settings that Linux makes there: 1 underrun
  recovery off, 2 programmed pipe slots, 4 plane slots; 7 is all. Each change of size now also records in `XeFBUnderrun` whether the
  display ran out of data in the new size.
- **Chromium browsers (Brave, Chrome 159) fell back to software rendering** when the Intel GPU is the only one (issue #3): ANV made a
  temporary file for its state table, and the browser's GPU sandbox refuses that file, so no Vulkan device came up. The table
  now lives in reserved memory. Checked on the G15 with Chrome 159, sandbox on: compositing, WebGL, WebGPU and video
  are accelerated on the Intel GPU. On this laptop with two GPUs, Chrome used to land on the NVIDIA GPU for the same reason; it now
  takes the Intel one by itself.
- **`XeGfxWebKit.kext` is injected again** (issue #3). The kext in 0.1.4 and 0.1.5 asked for `___cxa_atexit`, which neither the kernel nor
  Lilu has, so OpenCore refused it with `Invalid Parameter`, whatever its version; the one in 0.1.3 did not. The build now
  forbids that symbol and stops if any symbol cannot be found. Not booted yet.
- **Apps that convert video through VideoToolbox could hang on first use** (issue #3, Discord at about 400 % CPU). VideoToolbox's conversion shader takes
  seconds to translate, and every thread that needed it translated it again by itself. Now one thread translates and the others wait for
  the result, and the translator renders its substitution list once per function, not once per block. In a bench with an
  empty cache and four threads: 86 to 26 s of CPU, 23 to 16 s until the picture is ready. The shaders and the pictures are identical. The first
  use still takes seconds; later ones come from the cache. Reproduced with VideoToolbox, not in Discord itself.
- **Freezes when memory is nearly full:** the driver no longer searches for contiguous memory inside a frame when its store of ready
  pages runs out, and refills the store earlier. On by default; no freeze since on the G15 in a morning of normal
  use (2026-12-22); a long session with little free memory was not forced. `-xegfxnovmguard` or `debug.xegfx_vm_guard=0` turns it off; `-xegfxvmguard` also sizes the
  store by the memory (64 to 256 MB). `debug.xegfx_pages` now also counts what was allocated outside the store (`chunk_direct`, `page_single`).
- **Less GPU work in WindowServer when a window leaves full screen** (three switches; the first two on by default), bits in
  `/Library/GPUBundles/nvmtl-xe/xe-live`, read again every 250 ms. In a bench they give the same pixels in every test scene.
  On the G15, with three windows behind, leaving full screen went from 32 to 44 frames/s with the first two on (median of 6 each; longest
  gap 75 to 42 ms). The third added no clear gain there. Longer use has not been tested.
  - `33554432`: a pass that clears a linear surface draws into a tiled image, copied into the surface at the end. A 1339x851 window with
    8 blended layers went from 7.2 to 3.0 ms.
  - `67108864`: a pass that samples its own target reads it behind a barrier, instead of a copy of the whole target. Those copies were 1.7 ms
    of the 12.6 ms a request took while leaving full screen.
  - `134217728`: a pass that clears a texture larger than its area clears only the part drawn since the last whole clear in the same command
    buffer. In a bench the wait before such a pass went from 0.39 to 0.01 ms.
- **Half-precision constants in render shaders are read together** (switch, on by default in WindowServer: `NVMTL_SAFE_ALIGN4=1` for one process, or bit `268435456` of `xe-live` for
  WindowServer). The alignment guard told the compiler such data was only 2-byte aligned, so each 16-bit value was a memory read of its own
  for every pixel. In a bench, with the same pixels, QuartzCore's video colour conversion went from 3.4 to 2.3 ms for 917x516 with a Display P3
  target, and from about 2.1 to 1.8 ms with an sRGB one. In WindowServer, which runs the second kind here, the pass only went from 3.03 to
  2.93 ms, too little to tell from the run-to-run spread.
- **Shorter object lists** (switch, on by default: `xe-live` bit 536870912 for WindowServer, `NVMTL_SHARE_MEM=1` for one process). Each
  submission lists every memory the process has allocated, and the kernel spends about 2.5 us on each. Small images and private
  buffers can now share 32 MB blocks, so nothing is left out of the list. In a bench with 150 textures: 68 to 28 objects a submission,
  half the kernel time, same images. In WindowServer it does not help (133-190 objects a submission with it, 194 before): its list is
  about 290 separate memories, buffers and imported surfaces, which it does not merge. It does help there together with the next entry. The pass profile now prints what the list is made of.
- **Each submission lists only the memory it uses** (switch, on by default: `xe-live` bit 1073741824 for WindowServer, `NVMTL_USE_LIST=1` for one
  process), as Apple's Intel driver does. Metal says which resources a command buffer uses; the plugin now passes that to ANV
  (`mesa-submit-list.patch`). Heaps, residency sets, acceleration structures and indirect command buffers still list everything.
  In a bench with 150 surfaces and 150 buffers: 165 to 33 objects a submission, 190 to 84 us in the kernel, no wrong colour in 9000
  reads. Bit 2147483648 (or `NVMTL_USE_LIST=2`) only checks: it lists everything and logs what the short list would have missed.
  In WindowServer on the G15, with a video playing: the check found nothing missing in 5085 lists; then, two 9 s runs each, the kernel
  time per submission went from 402 to 275 us with it, and to 179 us with the shared blocks as well (180, 82 and 64 objects), no frame lost.
  The CPU use of WindowServer varied too much between runs to compare. Longer use has not been tested.
- **Colour compression (CCS) for 8, 16 and 32-bit images** (switch, on by default: `xe-live` bit 16384 for every process, images made from then on;
  `NVMTL_CCS=1` for one process). The plugin made every image viewable in any format, and ANV then leaves it uncompressed; it now names the
  formats. Images with shader write usage and heap images stay uncompressed. On the G15, same pixels in every bench: drawing a 4K R8 mask
  3.2 to 1.8 ms, scaling 4K down to 1080p 1.07 to 0.90 ms, most other scenes within 4 %, and one window-sized blended pass slower
  (0.23 to 0.27 ms). It is on in WindowServer and in apps on the G15
  since 2026-12-22, with no lost frame in the first 23 minutes; it was measured there only together with the next entry.
- **Window layers that a later opaque layer covers are not drawn** (switch, on by default: `xe-live` bit 8192 for WindowServer, `NVMTL_COVERED=1` for one
  process). While a window is animated over a playing video, WindowServer paints the whole window again for each video frame; for Safari, five
  window-sized layers lie under an opaque sixth. Large rectangles are recorded as indirect draws and the covered ones get an instance count of 0
  right before the submission, once the vertices are final. On the bench, that window went from 2.16 to 0.92 ms of GPU time; 600 random scenes gave the
  same pixels, and a deliberately wrong rule was caught in 201 of them. In WindowServer it works, but
  skipped only 4097 of 117572 large layers in the first 17 minutes; with it and colour
  compression on, leaving full screen over a playing video went from 44 to 54 frames/s (median of 12 each, same boot, alternating order).
  Entering full screen and the window animations did not clearly change.
- **Cheaper locks in the kernel**: finding the current thread, done on every lock, walked a chain of slots that grew with the number of
  threads (7 to 150 steps in a model of it); now 1 or 2. `debug.xegfx_threads` shows it. Not measured on a running system yet.
- **Decoded video goes straight into the client's surface** (off by default: the file `/Library/GPUBundles/nvmtl-xe/video-direct`, or
  `XEVIDEO_DIRECT=1`). The GPU copied each picture into a buffer and the CPU copied it again. CPU time per picture in a bench: AV1 1440p
  1.35 to 0.77 ms, H.264 1080p 0.89 to 0.63, HEVC 1080p 0.93 to 0.67, with the same bytes in 690 pictures. The VP9 decoder has the same
  change but was not compared. Not run in Safari yet. **Keep it off for now**: in one of the bench runs with it on, the GPU stalled for
  about 1 s and the screen lost a frame; the cause is not known. It did not happen again in 10 alternating runs or in
  118 decoder starts, three at a time, with the screen scrolling.
- **GPU time per render pass** (a diagnostic, does nothing unless asked): the request file can now name one process, a number of passes
  and `pixels`; each line also gives the draws, the shaded pixels, whether the target is loaded or cleared, and whether it is linear.

## rodgod-rr 0.1.5 (Dell G15 5530, `8086:a78b`, macOS 26.7.3)

**After updating:** the shaders are compiled again, so the first start and the first use of each app can be slow. This is normal.

Tested on the G15 on 2026-12-21, with NullMoth's NVIDIA driver loaded beside it. Where something was not tested, the entry says so.

New:
- **H.264 and HEVC (8 and 10 bit) encoding** on the Intel video engine, as VideoToolbox encoders, through Vulkan Video in ANV.
  60 frames of 720p came back from our decoder at 54.5 dB (H.264), 60.7 dB (HEVC) and 57.2 dB (HEVC 10 bit), at 5 to 9 ms a
  frame. `xegfxvideo=0` turns it off together with the decoders; `XEVT_NO_H264ENC=1` or `XEVT_NO_HEVCENC=1` in a process, one.
- **Colour profile, Night Shift and gamma on the display engine** instead of the GPU, on displays 12 and 13 (Tiger to Raptor
  Lake). Tested on Raptor Lake-S only, Night Shift and display sleep included. In one run of each, WindowServer used 15 %
  less CPU per frame and sent about half the command buffers. `xegfxagdc_fbcapex=0` turns it off. Meteor and Arrow Lake
  keep it on the GPU: their linearization table is different.
- **HiDPI modes, off by default** (`xeintelfbhidpi=1`): desktops of 2560x1440 up to 3840x2160 that the display engine shrinks
  to the panel, so a 1080p panel can look like 1280x720 up to 1920x1080 at 2x. Tested up to 4K at 120 Hz, display sleep
  included. The picture is sharper, but drawing that many pixels is heavy for a 16 EU GPU. The display clock goes up only in
  these modes. Tiger Lake and Alder/Raptor Lake-S only.

Laptops other than the G15:
- **Screen stuck at the Apple logo with only the cursor moving** (issue #1): when the EDID has no detailed timing close to the measured
  rate, the timing now comes from the display hardware. Without one macOS never sent a frame. Confirmed on an Alder Lake
  laptop (`46a8`) and on a Tiger Lake one (`9a49`, issue #2). `-xeintelfbnopipetiming` turns it off.
- **Firmware for every family** is in the kext: ADL-P/RPL-P, MTL/ARL and TGL/RKL (GuC 70.1.1, the version i915 asks for there)
  beside the one ADL-S and RPL-S use. The HuC also answers to the name Tiger and Rocket Lake ask for. No rebuild needed.
  Only the ADL-S/RPL-S one was tested with this build.
- Refresh rate label (issue #1: 58 Hz on a 60 Hz panel): the boot measurement could end between two frames, and an EDID
  timing with the totals the transcoder runs is now accepted up to 5 % from the measured rate. One with other totals
  gives only the rate.
- DisplayID timings (type I and VII) are read as well, the panel size in mm comes from the detailed timing, and the hardware
  cursor is claimed even when the plane is only free later (ideas from WTLIntelGfx PRs #38, #41 and #25).

Fixed:
- Boot stopped at the logo, rarely: arming the display pipe took the accelerator's lock before the framebuffer controller's
  gate, and WindowServer's `open()` the other way round. The gate now comes first.
- Boot counter: with the panel on the discrete GPU (iGPU as display-other, `0380`) XeGfx declines before counting a start, and a
  start whose stages end in an error is uncounted after three more minutes of uptime. Either one used to make the next
  boot on the Intel panel come up without Metal. A hang or a panic is still counted. `instalar.sh` warns when the counter
  would keep the next boot without Metal, and shows how to clear it.
- Cursor: a cursor changing size (shake to locate) showed parts of old images (issue #1). Every image is now 256x256, goes
  to the half of the memory that is not on screen and is flushed from the CPU cache before it is shown.
- The boot logo no longer shows for a moment when the refresh rate changes: the firmware's surface is cleared first.
  The progress bar jumping back to half before the desktop is gone on the G15 too, probably for the same reason.
- Camera RAW photos (Sony ARW and others) crashed Preview: the Metal plugin gave Core Image's RAW kernels their neighbours'
  parameter types. The translator also learned `llvm.copysign`, which the sharpening kernel uses. A 60 MP ARW now matches the
  CPU's picture at 56 dB.
- WebGL terminals (Claude and other Electron apps with xterm.js): the window went grey and the terminal white, because the
  translator refused a shader with 16 textures in a local array.
- Animated Memoji: compute stage-in accepts `half3` and `half`. VFX's three blend kernels failed to build, which crashed
  `SecurityAgent` and `loginwindow` on the `46a8` laptop (issue #1). The kernels build now; not confirmed there yet. An app denied in
  `nvmtl-xe-allow.txt` for this can be allowed again.
- Discord 2.0 (`path_tile_vertex`, issue #1): a `float2` read of a local struct of two ints. Tested on an equivalent shader, not in
  Discord itself.

Switches to measure, both off:
- `debug.xeaccel_boost=1` raises the GPU's minimum clock while WindowServer's composites are late (4 ms or more) and lowers it
  200 ms after the last one. On the G15 it made no clear difference in frames per second.
- `xegfxagdc_bgra=1` (boot-arg) tells CoreDisplay that the plane shows BGRA. Measured on the G15: no gain.

Building:
- `g15/compilar/fontes.sh` fetches everything by itself, firmware included.
- `g15/compilar/ferramentas.sh` builds the tools Mesa needs (LLVM, mesa_clc, meson) without Homebrew.
- `g15/modos.swift` lists the display modes and tries a HiDPI one that reverts by itself.

## rodgod-rr 0.1.4 (Dell G15 5530, `8086:a78b`, macOS 26.7.3)

**After updating:** the shaders are compiled again, so the first start and the first use of each app can be slow. This is normal.

Booted on the G15 on 2026-12-21, with NullMoth's NVIDIA driver loaded beside it: the stage 1 self test entered 9 of 9
pages, WindowServer's mipmapped views got their stand-ins (no mipmap refusals left), and no GPU hang.

Video decoding on the Intel GPU, now also HEVC and AV1:
- HEVC (Main and Main 10) is decoded on the Intel video engine through Vulkan Video in ANV (`VK_KHR_video_decode_h265`).
  VideoToolbox gets it as `hvc1` and `hev1`. The output matches Apple's software decoder frame by frame, and 7 JCT-VC
  conformance streams (TILES, SLIST, LTRPSPS) by the MD5 of the whole file. `XEVT_NO_HEVC=1` in a process turns it off.
- AV1 (Main profile, 8 and 10 bit) is decoded the same way (`VK_KHR_video_decode_av1`), as `av01` in VideoToolbox. It
  matches the libaom test vectors bit for bit (sizes, temporal and spatial layers), except film grain: ANV applies the
  grain only from Xe2 on, so those videos play without it. A video with spatial layers shows one frame per temporal unit.
- Mesa patch `mesa-av1-reference-scaling.patch`: each AV1 reference keeps its own size, so a reference of another size is
  scaled (spatial layers, resolution changes without a key frame). Motion field projection also needs the same height.
- HDR10 metadata (mastering display and content light level) is attached to the pictures of every codec.
- The Vulkan Video session code is shared by HEVC and AV1. It reserved at most 32 memory blocks per session; an AV1
  session needs more, which failed the first decode. It now takes up to 64 and frees them all when the session closes.
- Booted: QuickTime Player plays HEVC 1080p and AV1 2560x1440, Safari plays a local HEVC `.mov`, and YouTube AV1 1080p
  in Safari dropped 0 of 10266 frames. YouTube offers AV1 only for part of its videos; the others stay on VP9.

From the upstream issues (watchthelight-labs/WTLIntelGfx):
- #26: a kernel mapping of several physical ranges had only the first page of each range entered by IOKit. A first
  touch of another page with a spinlock held could not fault it in and panicked. Every page is now entered right after
  the mapping (`wireRange` and unwire), in `xg_vm_map_ranges` and `xg_vm_x_map_at`. The stage 1 self test maps 3+1+5
  pages and checks all nine.
- #31: read-only mipmapped 2D views of a buffer (WindowServer's icons and blur) were refused, and the caller took its
  slow path. They now get a stand-in refreshed at every submission, showing level 0. `NVMTL_NO_MIP_STANDIN=1` goes back.

## rodgod-rr 0.1.3 (Dell G15 5530, `8086:a78b`, macOS 26.7.3)

**After updating:** the shaders are compiled again, so the first start and the first use of each app can be slow. This is normal.

Booted on the G15 on 2026-12-18 and 19, with NullMoth's NVIDIA driver loaded beside it. Problems still open are in the
[known issues](KNOWN-ISSUES.md).

Video decoding on the Intel GPU:
- H.264 and VP9 (profiles 0 and 2) are decoded on the Intel video engine through Vulkan Video in ANV. The output matches
  Apple's software decoder (H.264) and 14 libvpx test vectors (VP9) bit for bit. Mesa is built with the video codecs.
- `libnmxvt.dylib` registers the decoder with VideoToolbox in every process, including `VTDecoderXPCService` and
  sandboxed Apple apps. It ranks 1200, above NullMoth's NVIDIA decoders, so a video does not wake the NVIDIA GPU.
  `xegfxvideo=0` at boot (or `NMXVT=0` in a process) turns it off.
- The accelerator publishes `IOGVAXDecode`, so VideoToolbox reports a VP9 hardware decoder from the moment a process
  starts. Safari asks this once, early, and offers VP9 only when the answer is yes. `-xegfxnovp9` turns it off.
- Booted: QuickTime Player plays H.264 on the Intel GPU, and YouTube in Safari plays VP9 at 3840x2160 and 60 frames per second.

Sandboxed apps (QuickTime Player, Safari's GPU process):
- A sandbox that denies `/dev/dri` gets its render node through an IOKit user client (`XGDR`). libdrm reports the PCI
  information and finds the nodes even when listing the folder is denied.
- Where the sandbox denies `pipe()` or `kqueue()`, libdrm uses a local socket in their place.
- The accelerator's state (`IOGVAXeGfxArmed`, `IOGVAXeGfxDual`) is published in the registry, for processes that may not read sysctls.
- XeGfxWebKit, an optional Lilu plugin loaded by OpenCore, lets Safari's GPU process map the Metal plugin and its
  libraries. Its sandbox otherwise refuses the executable mapping. It is a port of WhateverXe's hook (b00t0x, BSD-3) and
  admits only our files, and only in `com.apple.WebKit.GPU`. `-xegfxwebkitoff` turns it off.
- Shader caches work under those sandboxes. The translator's AIR and SPIR-V caches are written without `fsync`, which the
  sandbox denies. Mesa's disk cache stays on even when `getegid` is denied. Opening a YouTube video the second time took
  ~42% of one core in Safari's GPU process, down from ~235%.

Display:
- Composited frames are scanned out directly: the panel's plane points to WindowServer's surface, instead of the kernel
  copying each frame word by word. Booted with 2123 frames and no fallback, and YouTube 4K60 in Safari now drops frames
  only while the video opens (before: ~1000 of 15000). `-xegfxnoflip` or `debug.xeaccel_iop_xe_flip=0` goes back to the copy.

Window animations:
- Maximizing and restoring windows no longer stutters. The first time the GPU used a memory object, its pages were
  allocated one 4 KB page at a time inside the frame, so a 16 MB buffer took ~4000 allocations. Pages now come in 64 KB
  chunks, from a reserve that a background thread keeps zeroed (64 MB). The page cost is 0.6 µs instead of 6.6, and the
  slowest frames went from 70-386 ms of page work per half second to 49 ms at most. `-xegfxnochunk` turns it off. The
  sysctls are `debug.xegfx_vm_chunk`, `debug.xegfx_vm_pool` and `debug.xegfx_pages` (cost by object kind).
- Userptr objects take their pages with one lookup per contiguous segment instead of one per page.

Diagnostics (all off by default):
- `debug.xeaccel_drm_calls`: DRM calls per kind, with kernel time, and WindowServer counted separately.
- Plugin CPU profile (bit 4194304 in `/Library/GPUBundles/nvmtl-xe/xe-live`, or `NVMTL_PROF=1`): time per call kind and
  per draw step, and a `prof gpu` line with each command buffer's GPU timeline (submit to start, run, end to wake, GPU idle before it).
- Descriptor sets for binding tables can be recycled across command buffers (bit 16777216 in `xe-live`). In daily use on
  the G15, not on by default yet.
- `g15/anim-quadro.sh`, `g15/anim-gpu.sh`, `g15/anim-eb.sh`, `g15/prof-ws.sh`: frame time during window animations.

## rodgod-rr 0.1.2 (Dell G15 5530, `8086:a78b`, macOS 26.7.3)

**After updating:** the shaders are compiled again, so the first start and the first use of each app can be slow. This is normal.

Dual GPU: XeGfx runs beside NullMoth's NVIDIA driver, as on Windows. Booted on the G15 on 2026-12-18 with both loaded:
the Intel GPU composites, a window drawn by the RTX shows on the Intel panel, the RTX sleeps in GC6, and sleep and wake work.

- The boot with NullMoth hung at 45 %: both accelerators registered `debug.nvaccelfb`. Ours is now `debug.xeaccelfb`, and
  the other shared sysctls are `debug.xeaccel_*`.
- Apps saw only the Intel GPU: both plugins named their device class `NVMTLDevice`. Ours is `XeMTLDevice`.
- The Intel device reports `isLowPower` when another GPU is present, as on Apple's dual-GPU Macs, so the Intel GPU stays
  the default. Switch: boot-arg `xegfxdual` (absent = automatic, 0 = off, 1 = on), `debug.xeaccel_dual`. The switch itself is built, not yet run.
- Chromium (Electron apps) and CoreML/Vision still pick the NVIDIA GPU and keep it awake; on the G15 they are denied in
  NullMoth's `nvmtl-allow.txt` (`-Name` lines before `*`). Cause not found yet.

## rodgod-rr 0.1.1 (Dell G15 5530, `8086:a78b`, macOS 26.7.3)

**After updating:** the shaders are compiled again, so the first start and the first use of each app can be slow. This is normal.

Booted on the G15 (2026-12-17 and 18). With the screen lit and still the package reaches PC10 (it stayed in PC2), and
sleep from the menu ends at the lock screen.

- Screen power and sleep, off by default: `xeintelfbpower=<bits>` at boot or `debug.xefb_power` (root) at once; the G15
  boots with 20505. Watermarks, DMC firmware, display wells, PSR1, DC5/DC6 as in i915; panel, port and PLL off while the
  display sleeps, with retraining at wake; DC9 during system sleep. `debug.xefb_power_info` and `-xefbsleep` show what
  each setting did.
- Laptops with an NVIDIA GPU left without a driver: set `AAPL,iokit-ignore-ndrv` on it (INSTALL). Otherwise Apple's
  generic framebuffer takes it, and each sleep waits 30 s and skips the lock screen.

Changes since 0.1.0 (plugin on NullMoth 3.4.1, GPU priorities, cursor, Intel panel and Vision fixes), booted on the G15 from 2026-12-16:

- Fixed a rare panic, seen once, 66 s after a boot: "thread_invoke: preemption_level 1" in WindowServer, `idr_preload` under
  `drm_syncobj_get_handle`. LinuxKPI's `idr_preload` allocated with the thread pinned, which on XNU means preemption off, so
  an allocation that had to wait for memory stopped the machine. Every new syncobj and GEM handle goes through it. Built, not run.
- A command buffer that draws in an IOSurface or a drawable reports "scheduled" only once the GPU has finished it, in every app
  on Intel (it was so only for Chrome, Chromium and Edge). Unity presents its drawable from the scheduled handler and
  Electron can hand its layers over the same way; "scheduled" came 0.3 ms after the commit of a 770 ms frame, and the
  surface still showed an earlier frame. Measured with a test program, before and after;
  Novabench 3D no longer steps back (seen by the user).
  Bit 1048576 in `xe-live`: off.
- Hardware cursor: an image up to 128x128 goes to the next of four slots instead of over the one on screen, so the wait
  cursor no longer mixes two of its images (booted). Larger cursors are unchanged.
- `debug.nvaccel_iop_clk`: reads a test clock from each frame copied to the Intel panel (surface before and after the copy,
  and the panel), to find which step brings an old picture back. Off by default.
- GPU priorities, as in Apple's driver: the plugin takes the priority an app or WindowServer gives a
  command queue (`setGPUPriority:`, 0 1 2 4 5) and turns it into the same GuC bands as Apple's Intel driver (0, 2, 3, 1,
  0). Before, every request was refused and all work ran in one band. One Vulkan queue per process is kept: the i915
  context priority changes with the command buffer being submitted. Needs the new XeGfx kext (any process may raise its
  context, as on macOS; the highest user priority is the GuC's band 0) and the new Mesa; with older ones it stays in the
  default band. Bit 262144 in `xe-live` turns it off.
- A request that waits too long goes up a band: the GuC's bands are strict, and with the first build
  of the priorities a request in the last one waited 10 to 18 s while an app kept the GPU busy. 200 ms from band 3 to 2,
  2 s from 2 to 1, never to 0.
- Compute shaders whose groupshared counter is a one-element array (`groupshared int c[1]`, common in Unity) are translated
  (booted): six shaders of Novabench 3D were refused with "atomic i32 pointer targets Array" and skipped, which left part of the scene black.
- The GPU can switch to another process between the render passes of a frame (gfx 12.0). Mesa turns 3D preemption off on
  this generation, so WindowServer waited for the whole frame of an app whatever its priority. With a 170 ms frame of 60
  passes, a short job waits 4 to 5 ms instead of 159 ms; the app takes 230 ms instead of 175, because the rest of the
  screen now gets its share. A frame with one long pass or draw is still not interrupted. Measured on
  the panel with such an app: 117 compositions per second with both, 75 without the priorities, 12 without the switch
  points, 6 without either. Bit 524288 in `xe-live`: off.
- The plugin and the translator are now based on NullMoth 3.4.1 (they were on 2.6.2). Everything this driver adds for
  Intel is kept: surfaces drawn in their own pages, the copy taken for a target that samples itself, the barriers ANV
  needs, the recent descriptor sets, full-screen video on the Metal path.
- The recent descriptor sets skip pipelines with a GL uniform layout, new in 3.4.1: those sets hold one more descriptor.
- The plugin's Objective-C classes have names of their own (`tools/gera_nomes_xe.sh`), so it and NullMoth's NVIDIA plugin
  can live in one process. `NVMTLDevice` keeps its name until the accelerator kext asks for the new one.
- The plugin only ever treats the `NMXAccel` accelerator as its own, even with an NVIDIA accelerator beside it.
- Vision text recognition: no wrong reading in 48 on the short test, where 0.1.0's plugin had 6 in the same boot.
  Pixel-coordinate linear samples use the exact blend, not the hardware filter (`NVMTL_PIXEL_HW_FILTER=1` turns it on).
- Window and screen captures made by WindowServer were read before the GPU had drawn them (black or cut). WindowServer
  now waits for the surfaces it draws, except the panel's own (booted: 32 of 32 captures complete, 5-7 of 32 before).
- Intel panel: a frame the GPU had not finished within 100 ms was copied to the panel anyway, showing an older picture
  under heavy GPU load. The copy now waits up to 1 s, then keeps the current picture.
- Intel panel: WindowServer drew into a surface still queued for the panel (the queue takes four frames, it has three
  surfaces), so a newer frame was shown before an older one. It now waits for the surface to leave the queue
  (booted; the wait has not been seen acting yet).
- Shader libraries the in-process reader refuses now go to `nvmtl-air-dis`, packed beside the plugin.

## rodgod-rr 0.1.0 (Dell G15 5530, `8086:a78b`, macOS 26.7.3)

**After installing:** the shaders are compiled, so the first start and the first use of each app can be slow. This is normal.

First release of this repository, on top of gupaixao's G15 port and WTLIntelGfx `137618a`. Below this section the
history is WTLIntelGfx's. Kexts: XeGfx 0.0.48, XeGfxAccel 0.9, XeGfxAGDC 0.1.1, XeGfxIntelFB 0.15.

- Runs beside the daily drivers: the kexts match only the fake device ID of a separate test EFI.
- Brightness on any panel: AppleBacklight gives up on panels outside Apple's table, so the kext adds a curve itself. The
  lowest step no longer switches the screen off: it is 13/255. The kext should take the minimum from the machine's VBT, as
  i915 does, but could not read that table on the G15, so it used its built-in 13/255, which is also what the G15's table
  says. `XeFBBrightnessMin` in the I/O registry shows "firmware table -1" when this happens.
- Refresh rates within the EDID's range (120, 90, 60 and 48 Hz here) and smaller resolutions through the pipe scaler.
- Full screen video no longer takes WindowServer down: the layer stays on the Metal path.
- Faster start: shader translation folds the QuartzCore constants (NullMoth `ce9fe2a`), one surface mark per commit
  (NullMoth `b7e8013`), higher WindowServer queue priority (GeekAudio).
- `tools/report.sh` and issue forms for reports from other machines.
- Known: Vision text recognition is sometimes wrong; no hardware video; sleep is not tested.

## Unreleased (plugin, booted: N-384, 2026-11-26)

- Metal plugin: a texture barrier now refreshes the self-read snapshot. The finding is jxy333967's
  (samwu07/xegfx-thinkbook14plus-mtl issue 2), and a tester's rendering faults on a Core Ultra 5 225H went away with
  the same change. Writing 8192 to `/Library/GPUBundles/nvmtl/xe-live` turns it off for an A/B test. The test laptop
  showed no such fault before, and shows none with it: this boot proves only that it does no harm here.
- First WindowServer run on macOS 26.7.3 beta 25G416, with XeGfx 0.0.48, XeGfxAccel 0.9, XeGfxAGDC 0.1.1 and
  XeGfxIntelFB 0.10: stages 1 to 7, the Vulkan and Metal probes, then 300 s with WindowServer on the Intel GPU
  (12 accelerator clients). The plugin ran against the shader translator of NullMoth's 2.9 package.
- What the accelerated desktop is worth on this laptop at idle, 150 s each within the same half hour: composited in
  software the package averaged 93.5 C at 50.6 W with WindowServer at 70 to 220 % CPU; accelerated it averaged
  56.4 C at 17.0 W with WindowServer near 2 %. The laptop's cooler is weak, so the temperatures are high for this
  model; the power figures carry over better.

## XeGfxIntelFB 0.10 (booted: N-383, 2026-11-26)

XeGfx.kext itself is unchanged (0.0.48). This is the framebuffer kext for the built-in panel.

- The hardware cursor works with the firmware framebuffer at any GGTT base. 0.9 only took a framebuffer at
  `0xFF000000`, where the Legion's firmware puts it. 0.10 reads the base, stride and height of plane 1A, works out
  where the framebuffer ends and keeps the cursor's 64 pages above it; a framebuffer that reaches past `0xFFFA0000`,
  a tiled plane or a busy cursor plane still turns the hardware cursor off. The kernel log says which:
  `XeGfxIntelFB: hw cursor ready: 256x256 ARGB at GGTT fffa0000, firmware framebuffer ff000000-fffa0000`, or a
  "hw cursor off" line with the register values. Tested only on the Legion, where the base is the old fixed one;
  other bases are checked by reading the code, not on hardware.
- Boot guard fix. Every start of the kext counts in the NVRAM variable `xeintelfb-starts` and clears it 120 s later;
  two counted starts turn the kext off so a hanging panel driver cannot loop. Only the first clear of a boot ran, so
  a second start in the same boot stayed counted, and with one more leftover the kext stayed off for good while the
  panel ran on Apple's IONDRVFramebuffer without anything on screen saying so. Each start now arms its own clear.
  If the panel is on IONDRVFramebuffer and `nvram 7C436110-AB2A-4BBB-A880-FE41995C9F82:xeintelfb-starts` reads 2,
  delete the variable and restart.
- 0.9 (2026-10-31, not listed here before): hardware cursor on pipe A's cursor plane, 256x256 ARGB.
- Release `xeintelfb-0.10`: the kext with `install.sh` and `uninstall.sh` (they rebuild the auxiliary kernel
  collection; run them only with XeGfx not loaded).

## 0.0.48 (booted: N-372)

- Stage 4 moves the boot framebuffer out of the GuC area before i915 starts (WTLIntelGfx issue #13). When the GOP's
  GGTT mapping crosses `0xFEE00000`, its entries are copied to a free range below it and PLANE_SURF follows at the
  next vblank; a surface that ends below the top (including one at GGTT 0), or starts at or above it, is left alone. A
  reclaimed target is kept clear of every enabled plane and cursor. If the move is refused and the framebuffer still
  crosses the top, stage 4 stops before i915 starts, so the GuC image is not drawn over the panel. Replaces the
  separate XgFbMove kext for stages run by XeGfx.
  Written and tested by samwu07 on a ThinkBook whose framebuffer crosses the top (PR #16). On the Legion the boot
  surface sits at `0xFF000000`, so N-372 took the "not needed" path: status 0, stages 1 to 7 and the userland checks
  pass. The result is in the kernel log line "stage 4 boot framebuffer move" and in the GPU's `xegfx-fbmove` property.
- First run on macOS 26.7.3 beta (25G416): loads and passes stages 1 to 7 unchanged.
- `tools/link.sh` takes `NO_LINKCHECK=1` to skip the checks that read the kernel collections.
- Tester result (samwu07, ThinkBook 14+ 155H `7D55`, macOS 15.8.1 24H32, the released zip): stage 4 move status 1,
  `0xfe800000` to `0x80000000`, stages reach 7, desktop up
  ([report](https://github.com/watchthelight-labs/WTLIntelGfx/pull/16#issuecomment-6847114272)). The Legion (`7D67`) takes the not-needed path.

## 0.0.47 (booted: N-355)

- The stage 2 probe and the later stages find an Intel GPU whose PCI class is 0380 (display, other) as well as 0300. A MUX in discrete mode leaves the iGPU as 0380, so the probe found nothing on those machines (I-125, reported by two testers).
- Stage 4 no longer panics on GPUs older than Meteor Lake. i915 looks up the PCH's ISA bridge there, LinuxKPI names a kobject after that driverless device, whose name is NULL, and `xg_vsnprintf` read the NULL format string. It now prints "(fmt null)" as FreeBSD's kvprintf does (I-124, Alder Lake-P tester report in #3). Meteor Lake and Arrow Lake skip that lookup, which is why our machines never hit it.

## Unreleased (plugin, booted: N-319, N-320)

- Horizontal bands across the desktop while typing or scrolling are gone (I-119). An app's render pass or IOSurface write
  on ANV could still be running when WindowServer composited the surface, so a half-drawn frame reached the screen.
  On Intel, every process except WindowServer now waits at commit for command buffers that render or write an IOSurface.
  Writing 64 to `/Library/GPUBundles/nvmtl/xe-live` turns this off live for A/B tests. N-320: no bands with it on,
  bands within seconds with it off. mtlbench under load stays at 4.6 to 5.0 ms per frame.
- WindowServer waiting for its own command buffers (N-318) and a GPU barrier at the start of each command buffer
  (N-317) did not help; the barrier is still in, `NVMTL_XE_CB_BARRIER=0` turns it off.

## 0.0.46 (booted: N-300 to N-302)

- A userptr page that is being freed is never wired again (I-121). `vm_page_unwire` dropped the last wiring before `vm_page_free` took the run out of the table, so a new hold on the same page could take the count from 0 to 1 in between and `vm_page_free` panicked with "freeing wired page". It happened at the restart that ended N-299 after 5.6 hours under load. The restart that ended N-300, with the desktop live under the same load, did not panic.

The NvGfx `xe` side of the same runs:

- XeGfxIntelFB 0.6 publishes `VRAM,totalMB` on the GPU (3/4 of RAM above 4 GB, the size ANV gives its heap), so System Information shows "VRAM (Dynamic, Max): 24576 MB" on a 32 GB machine instead of the 15 MB firmware framebuffer (N-301). `xeintelfbvram=<MB>` overrides it.
- XeGfxIntelFB 0.7 reads the panel's EDID over eDP AUX A and measures the refresh rate from the pipe's frame counter. The panel gets its real name, size and 165 Hz, macOS applies the same display override it uses on the NVIDIA GPU, and the HiDPI 1280x800 mode is offered (N-302). Scaled sizes larger than half the panel still need the pipe scaler, which is not done yet.
- XeGfxIntelFB 0.8 names the GPU by generation ("Intel Arrow Lake Xe-LPG" for 7D67), and the Metal device on Intel uses the same name (built, not booted).
- Plugin: `NVMTL_XE_UNIFIED=1` in nvrm610.conf makes the Intel device report unified memory. Off by default; N-302 runs WindowServer with it on.
- Plugin: heap textures keep their swizzle and buffers record their memory type, which fixed the flat yellow Dock symbols (I-120). N-298 ran four hours of desktop under load with it.

## 0.0.45 (booted: N-295, N-296)

N-295 (`gtawake=2`) froze 16 minutes into the Intel desktop with the same rendezvous panic, so forcewake is not the I-116 cause. N-296 ran the same build with `xegfx.nvram_trace=0` and the Intel desktop stayed up for the full hour. The trace's NVRAM writes run in SMM on this firmware, where a CPU cannot answer the rendezvous interrupt, so the trace is now the main suspect. Leave it off for desktop runs.


- `xegfx.gtawake=1` holds every GT's wakeref, `=2` also takes forcewake on all domains, so the GT never enters RC6. Off by default. It mirrors what stopped the whole-Mac freezes on another Xe port (I-116). The implementation of `xg_i915_gtawake` is in the NvGfx fork's `gpu/xkpi` overlay.
- `XeGfxGt` in the registry reports `gtawake-gts`.

## 0.0.44 (built, not booted)

- `xegfx.irqoff_check=0` turns off the interrupts-off checker and its 20 ms wakeup, to A/B it against the I-116 freeze. The checker stays on by default.

## 0.0.43 (booted: N-290)

- The interrupts-off watchdog names the CPU and the caller before macOS hits its rendezvous timeout (I-116). On N-290 the Intel desktop stayed up for the 900 s test, the first run to do so since I-116 appeared.

## 0.0.42 (booted: N-289, crashed at about 15 to 20 s with the I-116 rendezvous panic)

- Reverts the blanket rwlock spin from 0.0.40, which caused rendezvous panics (N-287, N-288).
- `xg_map_mmap` takes the lookup lock before `rcu_read_lock` instead, which fixes the sleeping-lock-in-RCU panic on WindowServer's mmap path.

## 0.0.41

- Interrupt and handler counts in `debug.xegfx_spin`, for the N-287 stall.
- XeGfxIntelFB 0.5 names the iGPU so About This Mac shows "Intel Xe Graphics".

## 0.0.40

- rwlocks spin inside critical sections, after WindowServer's mmap-offset lookup blocked under `rcu_read_lock` and panicked (N-286). Reverted in 0.0.42.

## 0.0.39

- Logs why a userptr hold fails (WindowServer execbuffer EFAULT, N-283).
- XeGfxIntelFB 0.3 clears the guard with a zero count.

## 0.0.38 and earlier

See the git history. 0.0.38 rebases syncobj wait deadlines from Darwin's CLOCK_MONOTONIC onto the shim's ktime; 0.0.37 returns `ETIME` for LinuxKPI's `ETIMEDOUT` so Mesa sees `VK_TIMEOUT`.
