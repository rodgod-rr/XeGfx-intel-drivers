# Known issues

What is still open in 0.3.2, the latest release. Seen on the G15 unless the row says otherwise. Problems that a published version fixed are
in the [CHANGELOG](CHANGELOG.md): if you still see one of them, open an issue.

## Fixed in 0.3.2, waiting for a word from the laptop that had it

If you had one of these, tell us in the issue how 0.3.2 does, whether it works or not.

| Area | Problem |
|---|---|
| The GPU does not start with VT-d on | On an Inspiron 13 5320 (`46a6`, [#58](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/58)) stage 4 failed, and 0.3.1 wrote to memory that was not its own. Its owner found the same cause: with `DisableIoMapper` on, 0.3.1 works there. The fix works on the G15 with VT-d on; sleep with VT-d on was not tested. If the GPU still does not start, set `Kernel > Quirks > DisableIoMapper` in OpenCore. |
| S3 sleep on display 13 | On an XPS 13 9320 (`a7a0`, [#39](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/39)) the screen stayed black after S3. With 0.3.2-beta.1 it woke with a picture six times, and then WindowServer closed at a wake and the GPU was not found again. 0.3.2 starts a lost GPU again, which was not enough there ([#64](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/64)); 0.3.3 sets up again a GPU that was left on and lost its power, not confirmed there yet. Three earlier sleeps there never came back at all; the cause of those is not known. |
| Sleep on Tiger Lake | On an Inspiron 3501 (`9a49`, [#44](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/44)) the GPU stopped answering after a wake, and the next sleep ended in a panic after 180 seconds. The sleep no longer waits without a limit, and a GPU given up as lost is started again. Why the GPU stopped answering is not known. |
| Picture that tears and slides when the cursor moves | On display 13 with a fast screen, 1920x1080 at 60, 90 and 144 Hz in the report ([#50](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/50)). `-xeintelfbnohwc` avoids it. |
| Panel stays black after it was off | On a ThinkBook 14 G6 (`a7a0`, panel IVO M140NWHE R0, [#46](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/46)), with `xeintelfbpower=229376`. 0.3.2 trains the link with a second try and was not enough ([#60](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/60)); 0.3.3 changes three more things, not yet tested there. With the default display power it always woke. If it still fails, the log says what the port and the panel were showing (`grep why`). |
| Brightness stuck at the maximum after the panel was off | On an X1 Yoga Gen 6 (`9a49`) with `xeintelfbpower=98304` ([#43](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/43)). If it still happens, try `xeintelfbaux=9`. Without `xeintelfbpower` the panel stays on and it does not happen. |
| Brightness that goes up with every restart | With Night Shift on ([#41](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/41)). Seen and fixed on the G15 too, in one restart. |

## Open

| Area | Problem |
|---|---|
| WindowServer closes while the screen is captured | On an `a7a0` laptop with 0.3.2-beta.2 ([#54](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/54)). It ends with the same message as [#35](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/35), which 0.3.2 fixes, but the kernel's log is missing, so it may be another fault. |
| Whole-machine freezes | On a Vivobook 15 (i5-1235U, `46a8`) the machine froze with no panic report within 5 to 92 minutes in most starts of 0.3.0; 0.2.1-2 ran for 6 h 14 min without one ([#23](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/23)). It happened with and without IntelHybridCores, once with the GPU not started, and the logs show no GPU error. The cause is not known. 0.3.2 froze there too. If it happens to you, take IntelHybridCores out first, and record it with `xegfxbox=2` (from 0.3.3, see [INSTALL](docs/INSTALL.md)); 0.2.1-2 is the way back. |
| Panics with 64 GB of RAM | On an i9-13900HX (`a788`) with 64 GB, macOS panicked in unrelated places ([#32](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/32)). From 0.3.1 on, a Mac with more than 48 GB runs as with `-xegfxnochunk` by itself, which avoids it. With the blocks turned back on it panicked again within minutes. One of its panics (`pmap_recycle_page: page ... is referenced`) has a known cause, which does not depend on the amount of memory: a program ended while another one still used its GPU memory. That one is fixed in 0.3.2, tried on the G15 with a program that causes it. Whether the others have the same cause is not known. `-xegfxvmloose` does not avoid it. Lenovo's cloud recovery driver, which leaves bad pages behind on some models, is not loaded on that laptop. |
| Driver off after failed starts | Two starts in a row that are not confirmed (a crash, or a restart in the first two minutes) keep the driver off. It tries once more after a start that stays up for 3 minutes; if that one fails too, clear the counts with `sudo nvram xegfx-boot-starts=%00` and `sudo nvram -d 7C436110-AB2A-4BBB-A880-FE41995C9F82:xeintelfb-starts`, or run the installer again. |
| Deep sleep | Sleep and wake work with [S0ixStandby](https://github.com/labrouss/S0ixStandby) and the boot-arg `-xefbsleep`, but on the G15 the chipset does not reach its lowest state (SLP_S0), so sleep uses more battery than on Windows. A Latitude 7430 (`46a8`, [#9](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/9)) reaches it with DC9 on, which is off by default there. On a ROG Zephyrus M16 (`46a6`, [#6](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/6)) the package stops at PC2 even with it. |
| Early wakes with AirportItlwm | The Wi-Fi driver's boot-arg `-itlwmlidwake` ended sleeps after a moment on a Latitude 7430 ([#9](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/9)). Not XeGfx: leave it out. |
| Brightness on OLED panels | Panels dimmed through the display cable need the boot-arg `xeintelfbaux=1`, off by default. It works on a VivoBook K3502ZA ([#13](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/13)) and a Zenbook 14 UX3402ZA ([#22](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/22)). One sleep in eight woke to a black screen; 0.3.1 checks the panel's brightness after a wake and sends it again, not tried on such a panel yet. |
| External display as the only one | On a NUC11 (`9a49`, [#42](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/42)) DisplayPort, HDMI and USB-C all show the desktop. Up to 0.3.2 the display's data (EDID) is not read: no name, no colour profile and no list of refresh rates. The size is the one the firmware started in, so set `UEFI > Output > Resolution` to `Max` in OpenCore (this gave 3840x2160 there). Up to 0.3.2 a display that is switched off and on again stays black until a restart. 0.3.3 is meant to fix both and still has to be tested there; a USB-C one may stay black. |
| HiDPI modes | Off by default (`xeintelfbhidpi=1`). Sharper, but heavy for a small GPU. Custom resolutions are not read, and the sizes are checked only at the panel's own timing: on a 2560 x 1600 panel with a high refresh rate none may fit (`no larger size fits this display`, [#38](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/38)). |
| Full screen | Electron and Chrome windows show the old size, or grey, for a moment when entering or leaving full screen. Chrome does the same with its GPU use off. |
| Window animations | Zooming a window (45 to 60 frames per second) and leaving full screen with a video playing (about 54) can stay below 60 on a 16 EU GPU. Reduce transparency (Accessibility → Display) helps a little. |
| Scrolling | Smooth on the G15. Other laptops reported that browsers and lists scroll less smoothly than they should ([#1](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/1)); not checked there with 0.3.1. |
| First start and first use | Every update compiles the shaders again, so the first start after it is slow and the screen can stay black for about half a minute at login. An app or web page that draws something new can take a few seconds. The first small matrix product (sides of 1 to 4) in MPSGraph takes from 10 seconds to a minute. After that they come from the disk caches. |
| Screen mirroring | AirPlay encodes with Apple's software encoder: about 6 new frames per second at 1080p60 on a Latitude 7430 ([#35](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/35)). With 0.3.2-beta.2 and `-xegfxairplay`, off by default, the same laptop got 28 to 29 on its TV, from the second mirroring after a start on. |
| Discord's screen share | macOS refuses the low-latency encoding that Discord asks for (error -12902). A switch gives it our encoder, off by default (see the [CHANGELOG](CHANGELOG.md)): it opens in Discord on the G15, but no viewer has checked the picture yet. An app that finds the function by name at run time is not covered. |
| Video encoding in command-line tools | A program that never touches Metal, such as `ffmpeg`, does not find our encoder and stops with error -12908 ([#35](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/35)). Such a program can load it with `DYLD_INSERT_LIBRARIES`. |
| Core ML and Vision with two GPUs | They run on the NVIDIA GPU and wake it: Apple takes the first GPU that is not low-power. The file `/Library/GPUBundles/nvmtl-xe/ml-on-intel` keeps them on the Intel GPU, where they run slower. |
| `simd_*` functions outside compute | In fragment and vertex shaders the width is the one Mesa chooses (8, 16 or 32), and the driver cannot promise 32. Not tested there. |
| Camera RAW | Developing a 60 MP photo takes about 18 s on a 16 EU GPU, against 12 s on the CPU. |
| Tiger Lake | On an IdeaPad 5 (`9a49`, [#2](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/2)) with 0.1.6, Geekbench 6 Metal crashed in Horizon Detection and full-screen animations lagged. No newer report. |

## Betas and limits

| Area | What to expect |
|---|---|
| Panel on the NVIDIA GPU by the mux (beta) | Off unless you set `xegfxmux=1`. Tested on one laptop only (the G15), and only with the two NullMoth kexts in this release; a NullMoth update takes them out. Try it from a USB stick first. Sleep with an external monitor and long use still need testing. With no screen left, macOS takes about 30 s longer to go to sleep. |
| GC6 of the NVIDIA GPU (beta) | Off unless you set `nvrmgc6=1`; without it the NVIDIA GPU stays on when idle, which costs battery and heat. Tested on two laptops, the G15 (RTX 4050) and a ROG Zephyrus M16 GU603ZM (RTX 3060, [#17](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/17)), and only with the two NullMoth kexts in the zip. A hang during the sleep of the Mac is not covered by the start guard: see [GC6](docs/INSTALL.md#gc6-for-the-nvidia-gpu-beta). |
| NVIDIA only (iGPU off for the display) | The panel is then driven by NullMoth: 3 resolutions, 120 and 60 Hz only, and no brightness control. |
| Signing | Release binaries are signed ad hoc. With AMFI fully on, the Metal plugin does not load and the screen may stay black; AMFIPass alone has not been enough in any report ([#43](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/43)). With `amfi_get_out_of_my_way=1`, macOS 26 was reported to refuse new microphone and camera permissions without asking ([#3](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/3), [#9](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/9), [#10](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/10)). XeGfx Setup can sign the driver with a certificate of your own, and then AMFI stays on: see [docs/APP.md](docs/APP.md#run-the-driver-with-amfi-on). Tested on the G15 only. |
| P and E cores | Use [IntelHybridCores](https://github.com/rodgod-rr/IntelHybridCores), in place of CpuTopologyRebuild and never together with it. CpuTopologyRebuild with XeGfx panicked in one report ([#7](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/7)). |

## Fixed, not confirmed yet on the machine that reported it

| Fixed in | Problem |
|---|---|
| 0.3.1 | An app that freezes on a grey window (Roblox, [#33](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/33)). |
| 0.3.1 | The desktop restarts by itself when a window goes away while the GPU is busy ([#21](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/21)). |
| 0.3.0 | GarageBand closes at launch where the Intel GPU is the only one ([#8](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/8)); right on the G15. |
| 0.1.6 | Steam and other OpenGL apps lose parts of a page on `9a49` ([#2](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/2)); right on the G15. |

The machines that run this driver are in the [README](README.md). Found something else?
[Open an issue](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues) with the output of `bash tools/report.sh`.
