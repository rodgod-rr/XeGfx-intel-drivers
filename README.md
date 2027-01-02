# XeGfx Intel Graphics Driver for macOS

A Metal driver for Intel integrated GPUs that macOS does not support (Tiger Lake and newer), for OpenCore PCs and
laptops. Linux's i915 driver runs inside the macOS kernel, and Metal goes through Mesa's Vulkan driver for Intel (ANV).
It replaces WhateverXe and Apple's `AppleIntelTGLGraphics`. Kernel extensions, Metal plugin, shader translator and the video
decoders and encoders are all in this repository.

It is developed on a Dell G15 5530 (Raptor Lake-HX, `8086:a78b`), and users run it on other laptops and desktops from Tiger Lake to Raptor Lake: see [which GPUs](#which-gpus).
A GPU that is not in that list may have problems nobody has found yet. The driver itself is generic. Everything specific to that laptop is
in [`g15/`](g15/). It continues [gupaixao/xegfx-g15-5530](https://github.com/gupaixao/xegfx-g15-5530), which is built on
[watchthelight-labs/WTLIntelGfx](https://github.com/watchthelight-labs/WTLIntelGfx).

> **Research code.** It can panic or leave the screen black. Try it from a separate boot entry and keep a way back.

- Changes: [CHANGELOG.md](CHANGELOG.md). Downloads: the [releases page](https://github.com/rodgod-rr/XeGfx-intel-drivers/releases)
- Known problems: [KNOWN-ISSUES.md](KNOWN-ISSUES.md)
- Installing with the app, XeGfx Setup (also diagnosis, updates, test EFI, rescue stick, monitor): [docs/APP.md](docs/APP.md)
- Installing by hand, and the boot arguments: [docs/INSTALL.md](docs/INSTALL.md) ([简体中文](docs/INSTALL.zh-CN.md))
- How it works: [docs/HOW-IT-WORKS.md](docs/HOW-IT-WORKS.md)
- Contributing and test reports: [CONTRIBUTING.md](CONTRIBUTING.md)

| | |
|---|---|
| macOS | 26 Tahoe, x86_64 (built on 26.7.3, 25G342; tested on 26.7.3 and 26.7.5, 25G450; users also report 26.7.4, and Sequoia 15.8.3 and 15.8.4) |
| GPUs | Intel Xe (gfx 12) iGPUs from Tiger Lake on; reported working on Tiger, Alder and Raptor Lake: [the list](#which-gpus) |
| Metal | through ANV (Mesa's Vulkan driver), with NullMoth's Metal plugin and translator |
| Video | H.264, HEVC (Main, Main 10), VP9 and AV1 (Main, 8 and 10 bit) decoding on the Intel video engine, through VideoToolbox. H.264 and HEVC (8 and 10 bit) encoding on the same engine. AV1 film grain is not added: this GPU generation's video engine has no film grain synthesis. In Safari it needs XeGfxWebKit |
| Display | built-in panel with every refresh rate, vblank and brightness; colour profile and Night Shift on the display engine; optional HiDPI modes; screen power saving (PSR1, DC5/DC6) |
| Also | dual GPU next to [NullMoth's NVIDIA driver](https://github.com/nullmoth/nvidia-macos-driver); sleep and wake |

## How it works

```
Metal app ─► NVMTLDriverXe.bundle ─► translator (Apple AIR → SPIR-V) ─► ANV (Mesa Vulkan) ─► libdrm ─► XeGfx (i915) ─► GPU
                                                                                                          │
WindowServer ─► XeGfxAccel (composited frames, zero-copy scan-out) ─► XeGfxIntelFB (panel) ◄──────────────┘
```

| Component | Path on disk | Source |
|---|---|---|
| GPU driver: Linux i915 on LinuxKPI | `/Library/Extensions/XeGfx.kext` | `xkpi/` (drm-kmod), `shim/` (FreeBSD LinuxKPI on XNU) |
| Accelerator that WindowServer composites through | `/Library/Extensions/XeGfxAccel.kext` | `kexts/XeGfxAccel` (from NullMoth) |
| Framebuffer: panel, brightness, screen power | `/Library/Extensions/XeGfxIntelFB.kext` | `kexts/XeGfxIntelFB` |
| Display policy shim | `/Library/Extensions/XeGfxAGDC.kext` | `kexts/XeGfxAGDC` (from NullMoth) |
| Metal plugin | `/Library/GPUBundles/NVMTLDriverXe.bundle` | `plugin/` (from NullMoth 3.4.1) |
| Shader translator | `/Library/GPUBundles/nvmtl-xe/libnvmtl_translate.dylib` | `translator/` (LGPL-3.0, based on metal2vulkan) |
| Vulkan driver (ANV) and libdrm | `/Library/GPUBundles/nvmtl-xe/` | `package/patches/` and `userland/` (patches on Mesa and libdrm) |
| VideoToolbox decoders and encoders | `/Library/GPUBundles/nvmtl-xe/libnmxvt.dylib` | `video/` |
| GuC and HuC firmware | inside `XeGfx.kext` | Intel, unmodified (linux-firmware `i915/`) |
| Safari's GPU process (video in Safari) | `XeGfxWebKit.kext`, loaded by OpenCore after Lilu | `kexts/XeGfxWebKit` |

The kexts are separate from the NVIDIA driver's: they have their own names, sysctls and Metal device class, and their own
plugin folder and app list (`/Library/GPUBundles/nvmtl-xe-allow.txt`). With NullMoth installed, its files stay as they are.

## Install

The easiest way is **XeGfx Setup**, the app on the [releases page](https://github.com/rodgod-rr/XeGfx-intel-drivers/releases). It checks your
Mac, prepares the test EFI, installs and updates the driver, and makes a rescue stick. The full guide is [docs/APP.md](docs/APP.md).

The kexts match only a fake device ID (`ffff`), so on a normal boot none of them takes the GPU. A second OpenCore EFI, on a USB stick,
gives the iGPU that ID and adds `xegfxboot=1`. If you boot without the stick, your Mac starts as before.

**First installation**

1. Read [what you need](docs/INSTALL.md#what-you-need). AMFI has to accept the driver, which has no Apple signature; if it would not, the app does not install it.
2. Download `XeGfx-Setup-<version>.zip`, open it and move **XeGfx Setup** to the Applications folder. The first time, macOS blocks it: click
   **Open Anyway** in System Settings > Privacy & Security.
3. In **This Mac**, see what the app says about your GPU and whether the diagnosis passed.
4. Copy your working EFI to a FAT32 USB stick. In **Install** > **Test EFI**, choose the stick and XeGfx, read **What will change**, and click **Prepare the stick…**.
5. In your normal EFI, list `boot-args` under `NVRAM` > `Delete`, or the normal boot inherits the stick's. The app never changes the internal disk's EFI, so you do this one yourself.
6. In **XeGfx graphics driver**, click **Check for updates**, then the button with the version. Type your password in the macOS window and wait for **Installed**.
7. Restart and choose the stick in the computer's boot menu.

If the screen stays black, hold the power button and start without the stick.

**Updating:** click **Check for updates** again. The app offers to make a rescue stick first; accept it if you have none. The app does not
update itself: get the new one from the releases page. **Removing:** click **Remove…**.

### Without the app

The same driver installs from Terminal. You prepare the test EFI by hand, as in [docs/INSTALL.md](docs/INSTALL.md).

```bash
shasum -a 256 -c XeGfx-<version>.zip.sha256
```
```bash
unzip XeGfx-<version>.zip && cd XeGfx-<version>
```
```bash
sudo bash instalar.sh ensaio
```
```bash
sudo ADHOC=1 bash instalar.sh instalar
```

`ensaio` only builds the new kernel collection in a temporary folder. `instalar` backs up the auxiliary kernel
collection, copies the kexts and the plugin, and checks that every kext you already had is still there. To undo it:
`sudo bash instalar.sh voltar`, which also works from Recovery.

**Do not run `package/install.sh` on your daily system.** It moves Apple's kexts aside, rebuilds the auxiliary kernel
collection, lowers SIP and AMFI, and adds a LaunchDaemon that can reboot the machine.

### After installing

**The first start after installing or updating can be slow.** Every update makes macOS compile the shaders again, so the
desktop, and each app the first time you open it, can take longer and heat the CPU. After that they come from the disk caches.

Do not run `spindump` or `stackshot` while the driver is loaded: they have panicked a G15.

### Boot arguments

| Boot-arg | Effect |
|---|---|
| `xegfxboot=1` | required: the core and the panel start only with it |
| `-xegfxteste` | required up to 0.3.0, next to `xegfxboot=1`: the service that confirms a good start runs only with it. Without it the driver turns itself off after a few restarts |
| `xegfxdual` | dual GPU: absent = automatic (on when another GPU has a Metal driver), `0` = off, `1` = on |
| `xeintelfbpower=<bits>` | screen power saving at boot, the same bits as `debug.xefb_power` (CHANGELOG 0.1.1); 249881 on the G15 |
| `-xegfxnoflip` | copies each composited frame to the panel instead of scanning it out directly (the default before 0.1.3) |
| `xegfxflippause=0` | on a fast panel set to a slower rate (120 Hz at 60 or 48), polls for each frame as up to 0.3.1 instead of sleeping until it is shown; `debug.xeaccel_iop_xe_flip_pause` until the next start |
| `-xegfxnochunk` | allocates GPU object pages one at a time, as before 0.1.3 |
| `xegfxagdc_scaled=0` | macOS copies the whole screen once more per frame in every resolution but the panel's own, as up to 0.3.0; try it if the picture is wrong only there |
| `-xegfxnoaging` | the GPU's queue as up to 0.3.0: behind heavy programs an ordinary one can wait 2 s (`debug.xegfx_aging`) |
| `-xegfxnovmstretch`, `-xegfxnovmkpages` | memory of new pictures taken page by page, and nothing kept for their lists, as up to 0.3.0 (`debug.xegfx_vm_stretch`, `debug.xegfx_vm_kpages`) |
| `-xegfxnovmguard` | allows the contiguous memory search inside a frame again, as in 0.1.3 to 0.1.5 (can freeze the screen when memory is nearly full) |
| `-xegfxvmguard` | larger store of ready pages, by the memory (64 to 256 MB) |
| `-xegfxvtd` | starts even when VT-d translates the iGPU's memory addresses, which XeGfx does not support (it stops and says so in the log) |
| `-xegfxfixedpool` | the store of ready pages stays at its boot size instead of growing with a large desktop |
| `xegfxmux=1` | **beta, needs more testing:** moves the built-in panel of a laptop with a display mux to the NVIDIA GPU and back while macOS runs (off by default; tested on one laptop; `xegfx-mux nvidia`, `intel`, `status`, see [INSTALL](docs/INSTALL.md); needs the two NullMoth kexts that come in the zip, `instalar.sh mux`, and `nvfbmuxpanel=1 nvrmmux=1 nvrmacpibl=1`) |
| `xegfxboost=0` | turns off a step that is on by default since 0.3.1 (up to 0.3.0 it needs `xegfxboost=1`): the GPU's minimum clock goes up while the desktop's frames are late, and down 200 ms after the last one. Smoother window animations; a load late for more than 10 s, such as a video, does not keep it up |
| `xegfxpm=0` | does not take the GPU down before a sleep and bring it up after it, as versions up to 0.3.0 did unless `xegfxpm=1` was set. `2` also puts its PCI function in D3 |
| `xeintelfbhdmi=1` | **experimental, Dell Inspiron 5510 board only:** requires `xegfxboot=1 -xegfxnoflip xegfxpm=0` explicitly, no active mux or `-xefbsleep`; default off. Activation is explicit; display sleep takes HDMI offline until a restart. The verified Dell boot recipe also requires `xeintelfbhdmiboot=1` with a supported sink connected at boot for early preparation and binding; activate stage 3 explicitly. Manual-only setup is not validated on this tree. Hotplug/audio, resume, and other boards are outside this draft. |
| `xeintelfbhidpi=1` | HiDPI modes, off by default: sharper, but heavy for small GPUs |
| `xegfxagdc_fbcapex=0` | colour profile, Night Shift and gamma back on the GPU; try it if colours look wrong |
| `xegfxvideo=0` | turns off the Intel video decoders and encoders |
| `-xegfxnovp9` | does not report VP9 as a hardware decoder |
| `-xegfxwebkitoff` | turns off XeGfxWebKit |
| `-xeintelfbnomodes`, `-xeintelfbnobl`, `-xeintelfboff` | only the firmware's mode / no brightness control / Apple's basic framebuffer |

### If parts of the screen are black or missing

XeGfx makes the desktop cheaper in many ways: colour compression, a panel and windows drawn in tiles, apps that do not wait for
the GPU, less CPU work per frame. This turns all of it off. Most of it stops at once, the rest after a restart; then please [tell us](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues):

```
echo 0 | sudo tee /Library/GPUBundles/nvmtl-xe/xe-live
```

`sudo rm /Library/GPUBundles/nvmtl-xe/xe-live` turns it on again.

More in [docs/INSTALL.md](docs/INSTALL.md).

## Dual GPU

On a laptop with an Intel iGPU and an NVIDIA GPU, XeGfx runs next to NullMoth's NVIDIA driver, as on Windows. The Intel GPU
drives the panel and composites the desktop. An app that picks the NVIDIA GPU draws there, and the Intel GPU shows its
frames. Sleep and wake work with both drivers loaded, and none of this needs a change to NullMoth. The Intel device reports itself as the low-power one, as on Apple's dual-GPU Macs. The Intel
video decoder ranks above NVIDIA's, so playing a video does not use the NVIDIA GPU.

**From 0.3.1 the NVIDIA GPU can sleep when no app uses it (GC6). This is a beta: off by default, and tested on two laptops.** It needs
the two NullMoth kexts in the zip and the boot argument `nvrmgc6=1`: see [GC6](docs/INSTALL.md#gc6-for-the-nvidia-gpu-beta). The official
NullMoth 3.4.1 does not have it: with that one the NVIDIA GPU stays on when idle, unless you use its own power-off (`nvrtd3=1`, see its docs),
which we have not tested with XeGfx.

## Which GPUs

| GPU | Status |
|---|---|
| Raptor Lake-HX `a78b` | works on two machines (Dell G15 5530, in daily use, macOS 26; Jiguang X 2024 with an i7-14650HX, 2560x1600, macOS 26, [issue 56](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/56), and 15.8.4, [issue 57](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/57)) |
| Meteor Lake, Arrow Lake | not tested here; [WTLIntelGfx reports](docs/README-WTLIntelGfx.md) working desktops |
| Alder Lake-U `46a8` | works on three machines (ASUS Vivobook 15, [issue 1](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/1); Dell Latitude 7430, [issue 9](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/9); Acer Aspire 3 A315-59, [issue 33](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/33); macOS 26) |
| Raptor Lake-P `a7a0` | works on three machines (Dell XPS 13 9320, [issue 15](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/15); Infinix ZeroBook 13, [issue 16](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/16); a B760 desktop board with an i7-1370P and a 4K display over DisplayPort, [issue 34](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/34); macOS 26); sleep in S3 needs 0.3.2 or newer, and is still being tested: up to 0.3.1 the picture did not come back ([issue 39](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/39)) |
| Raptor Lake-U `a7a1` | works on one machine (Dell 3450, macOS 26, [issue 49](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/49)) |
| Alder Lake-H and P `46a6` | works on six machines (Honor MagicBook V14 2022, macOS 26, [issue 17](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/17); ASUS Zenbook 14 UX3402ZA, macOS 26, [issue 22](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/22); ASUS ROG Zephyrus M16, macOS 26, [issue 6](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/6); ASUS VivoBook K3502ZA, macOS 15.8.4, 0.3.0 included, [issue 13](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/13); a laptop with an i9-12900H, 2560x1600, macOS 15.8.3, [issue 55](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/55); Dell Inspiron 13 5320 with an i7-1260P, 2560x1600, macOS 26, [issue 58](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/58), where 0.3.1 needs `DisableIoMapper` in OpenCore) |
| Alder Lake-H `46a3` | one report of a working desktop, with v0.2.2-beta.1 and the owner's own change to the framebuffer kext (Acer Aspire 5 A515-57, macOS 26, [issue 14](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/14)) |
| Tiger Lake `9a49` | works on four machines (Lenovo IdeaPad 5 14ITL05, macOS 15.8.4, [issue 2](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/2); Huawei MateBook D 15 2021, macOS 26, [issue 47](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/47); Lenovo ThinkPad X1 Yoga Gen 6, 3840x2400, macOS 26, [issue 48](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/48), and 15.8.3, [issue 53](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/53); Intel NUC11PAHi5, external display only, [issue 42](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/42)); on a Dell Inspiron 3501 the GPU was lost after a sleep ([issue 44](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/44)) |
| Other Alder and Raptor Lake, Rocket Lake | not tested |

A GPU is marked as working only after someone has run it. [Tell us about yours](CONTRIBUTING.md), also when it failed:
**Send report…** in the app, or `bash tools/report.sh > report.txt`.

## Known issues

The problems we know about are listed in [KNOWN-ISSUES.md](KNOWN-ISSUES.md). Read it before you open an issue.

## Build from source

[g15/compilar](g15/compilar) has the order. Briefly: `g15/compilar/fontes.sh` fetches the sources at the pinned
revisions, `build/build_xegfx.sh` and the other `build/build_*.sh` build the kexts, plugin and translator,
`g15/compilar/mesa.sh` builds Mesa and libdrm with the patches in `package/patches/`, and `tools/release.sh <version>` makes
the zip from a tested package. More in [CONTRIBUTING](CONTRIBUTING.md).

## Credits

[watchthelight](https://github.com/watchthelight) (WTLIntelGfx), [gupaixao](https://github.com/gupaixao) (the G15 port and
installer), [samwu07](https://github.com/samwu07), [Fromnowon](https://github.com/Fromnowon),
[GeekAudio](https://github.com/GeekAudio), [NullMoth Systems](https://github.com/nullmoth/nvidia-macos-driver),
[acidanthera](https://github.com/acidanthera/WhateverGreen), b00t0x (the WhateverXe sandbox hook behind XeGfxWebKit),
[ClaudevanAndrade](https://github.com/ClaudevanAndrade) (found why the installer left Apple kexts out, issue 5; HDMI on Tiger
Lake, proposed in issue 11), [ARMINCHEN789](https://github.com/ARMINCHEN789) (the app in Simplified Chinese) and [rodgod-rr](https://github.com/rodgod-rr). More in the [upstream README](docs/README-WTLIntelGfx.md). Third-party code:
NullMoth (Metal plugin, accelerator and AGDC kexts), Mesa and libdrm, drm-kmod, Linux i915, FreeBSD LinuxKPI,
metal2vulkan, Intel GuC/HuC firmware.

## License

Free, with the source code included. It cannot be sold or used commercially.

- Own code: BSD 2-Clause ([LICENSE](LICENSE)).
- Metal plugin, accelerator and AGDC kexts: **PolyForm Noncommercial 1.0.0** (NullMoth), so the driver as a whole cannot be used commercially. The file-specific exception `kexts/XeGfxIntelFB/xefb_hdmi_native.h` retains the same license and notice.
- `translator/`: LGPL-3.0-or-later, from metal2vulkan.
- Mesa, libdrm, drm-kmod, LinuxKPI: their own licenses. Intel firmware: Intel's redistribution license.

Folder by folder in [NOTICE](NOTICE).


### Experimental Dell HDMI activation

For the physically verified Dell recipe, add `xeintelfbhdmiboot=1` to the
required opt-in boot arguments above and boot with a supported sink connected.
Check `sysctl debug.xeaccel_hdmi_stage debug.xefb_hdmi_prepare_progress`;
when early preparation and binding have reached stage 2, explicitly request
stage 3 once AGDC and WindowServer clients are ready. A manual-only
1/2/3 sequence has not been validated on this tree.

For experimental manual setup issue `sudo sysctl -w debug.xeaccel_hdmi_stage=1`; it can
return busy while the asynchronous framebuffer preparation is in progress.
Repeat step 1 only when preparation completed. Then issue
`sudo sysctl -w debug.xeaccel_hdmi_stage=2` to bind, and
`sudo sysctl -w debug.xeaccel_hdmi_stage=3` when the real AGDC and
WindowServer clients are present. In early-boot mode stages 1 and 2 may
already be complete; do not repeat a completed stage. Stage 0 explicitly
stops this boot's HDMI session. Do not bypass refused gates or restart
WindowServer to force activation.

On the original isolated tree, plugging HDMI before stage 1 caused an IRQ
storm that persisted after unplugging. On the final physically tested DRAIN
revision (`ddcea078`), a good boot reported
`XeFBHDMIEarlyIRQ = guard=1 imr=3c853f07->3c873f07 iir=00000000->00000000`.
The boot without HDMI opt-in and display sleep were also tested. Extended
1080p/720p, unplug/replug and active-HDMI restart were verified; display
sleep leaves HDMI offline while the panel recovers. Mirroring can show an
intermittently disappearing cursor (known issue). HDMI audio, full hotplug,
resume and physical X-tile validation are not claimed by this draft.
