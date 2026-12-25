# XeGfx Intel Graphics Driver for macOS

A Metal driver for Intel integrated GPUs that macOS does not support (Tiger Lake and newer), for OpenCore PCs and
laptops. Linux's i915 driver runs inside the macOS kernel, and Metal goes through Mesa's Vulkan driver for Intel (ANV).
It replaces WhateverXe and Apple's `AppleIntelTGLGraphics`. Kernel extensions, Metal plugin, shader translator and the video
decoders and encoders are all in this repository.

It is developed on a Dell G15 5530 (Raptor Lake-HX, `8086:a78b`) and also works on an Alder Lake laptop (`8086:46a8`).
Other GPUs may have problems nobody has found yet: see [which GPUs](#which-gpus). The driver itself is generic. Everything specific to that laptop is
in [`g15/`](g15/). It continues [gupaixao/xegfx-g15-5530](https://github.com/gupaixao/xegfx-g15-5530), which is built on
[watchthelight-labs/WTLIntelGfx](https://github.com/watchthelight-labs/WTLIntelGfx).

> **Research code.** It can panic or leave the screen black. Try it from a separate boot entry and keep a way back.

- Changes: [CHANGELOG.md](CHANGELOG.md). Downloads: the [releases page](https://github.com/rodgod-rr/XeGfx-intel-drivers/releases)
- Known problems: [KNOWN-ISSUES.md](KNOWN-ISSUES.md)
- Installing with the app, XeGfx Setup (also diagnosis, updates, test EFI, rescue stick, monitor): [docs/APP.md](docs/APP.md)
- Installing by hand, and every boot argument: [docs/INSTALL.md](docs/INSTALL.md)
- How it works: [docs/HOW-IT-WORKS.md](docs/HOW-IT-WORKS.md)
- Contributing and test reports: [CONTRIBUTING.md](CONTRIBUTING.md)

| | |
|---|---|
| macOS | 26 Tahoe, x86_64 (built and tested on 26.7.3, 25G342; users also report 26.7.4, 25G429, and 26.7.5, 25G450) |
| GPUs | Intel Xe (gfx 12) iGPUs from Tiger Lake on; working on Raptor Lake-HX `a78b` and Alder Lake-U `46a8` |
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
| Vulkan driver (ANV) and libdrm | `/Library/GPUBundles/nvmtl-xe/` | `userland/` (patches on Mesa and libdrm) |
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
| `xegfxdual` | dual GPU: absent = automatic (on when another GPU has a Metal driver), `0` = off, `1` = on |
| `xeintelfbpower=<bits>` | screen power saving at boot, the same bits as `debug.xefb_power` (CHANGELOG 0.1.1); 249881 on the G15 |
| `-xegfxnoflip` | copies each composited frame to the panel instead of scanning it out directly (the default before 0.1.3) |
| `-xegfxnochunk` | allocates GPU object pages one at a time, as before 0.1.3 |
| `-xegfxnovmguard` | allows the contiguous memory search inside a frame again, as in 0.1.3 to 0.1.5 (can freeze the screen when memory is nearly full) |
| `-xegfxvmguard` | larger store of ready pages, by the memory (64 to 256 MB) |
| `xegfxmux=1` | **beta, needs more testing:** moves the built-in panel of a laptop with a display mux to the NVIDIA GPU and back while macOS runs (off by default; tested on one laptop; `xegfx-mux nvidia`, `intel`, `status`, see [INSTALL](docs/INSTALL.md); needs the two NullMoth kexts that come in the zip, `instalar.sh mux`, and `nvfbmuxpanel=1 nvrmmux=1 nvrmacpibl=1`) |
| `xegfxboost=1` | raises the GPU's minimum clock while the desktop's frames are late, and lowers it 200 ms after the last one (off by default). Smoother window animations; at most 0.1 W more with video on AC power, not measured on battery yet |
| `xegfxpm=1` | takes the GPU down before a sleep and brings it up after it (off by default; three Deep Idle sleeps and a maintenance wake on the test laptop so far, not tried with S3 or hibernation). `2` also puts its PCI function in D3 |
| `xeintelfbhidpi=1` | HiDPI modes, off by default: sharper, but heavy for small GPUs |
| `xegfxagdc_fbcapex=0` | colour profile, Night Shift and gamma back on the GPU; try it if colours look wrong |
| `xegfxvideo=0` | turns off the Intel video decoders and encoders |
| `-xegfxnovp9` | does not report VP9 as a hardware decoder |
| `-xegfxwebkitoff` | turns off XeGfxWebKit |
| `-xeintelfbnomodes`, `-xeintelfbnobl`, `-xeintelfboff` | only the firmware's mode / no brightness control / Apple's basic framebuffer |

### If parts of the screen are black or missing

Seven switches that make the desktop cheaper are on by default since 0.1.6, and so far only the G15 has run them. This turns them
all off, without a restart; then please [tell us](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues):

```
echo 0 | sudo tee /Library/GPUBundles/nvmtl-xe/xe-live
```

`sudo rm /Library/GPUBundles/nvmtl-xe/xe-live` turns them on again.

More in [docs/INSTALL.md](docs/INSTALL.md).

## Dual GPU

On a laptop with an Intel iGPU and an NVIDIA GPU, XeGfx runs next to NullMoth's NVIDIA driver, as on Windows. The Intel GPU
drives the panel and composites the desktop. An app that picks the NVIDIA GPU draws there, and the Intel GPU shows its
frames. Sleep and wake work with both drivers loaded, and none of this needs a change to NullMoth. The Intel device reports itself as the low-power one, as on Apple's dual-GPU Macs. The Intel
video decoder ranks above NVIDIA's, so playing a video does not use the NVIDIA GPU.

**By default the NVIDIA GPU does not power itself down when idle.** NullMoth 3.4.1 has no GC6. It has a power-off of its own,
off unless you ask for it (`nvrtd3=1`, see its docs), which we have not tested with XeGfx. On the Dell G15 the GPU sleeps in
GC6 with changed NullMoth kexts and extra kexts written for that laptop. The changed kexts are the ones this release brings
for the display mux, but GC6 is off in them and has not been tried on any other laptop, so XeGfx Setup does not offer it yet.

## Which GPUs

| GPU | Status |
|---|---|
| Raptor Lake-HX `a78b` | **works on one machine** (Dell G15 5530, macOS 26) |
| Meteor Lake, Arrow Lake | not tested here; [WTLIntelGfx reports](docs/README-WTLIntelGfx.md) working desktops |
| Alder Lake-U `46a8` | works on two machines (ASUS Vivobook 15, [issue 1](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/1); Dell Latitude 7430, [issue 9](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/9); macOS 26) |
| Raptor Lake-P `a7a0` | works on two machines (Dell XPS 13 9320, [issue 15](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/15); Infinix ZeroBook 13, [issue 16](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/16); macOS 26); do not let it sleep in S3 yet: the picture does not come back |
| Alder Lake-H `46a6` | works on two machines (ASUS ROG Zephyrus M16, macOS 26, [issue 6](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/6); ASUS VivoBook K3502ZA, macOS 15.8.4, [issue 13](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/13)) |
| Alder Lake-H `46a3` | one report of a working desktop, with v0.2.2-beta.1 and the owner's own change to the framebuffer kext (Acer Aspire 5 A515-57, macOS 26, [issue 14](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/14)) |
| Tiger Lake `9a49` | works on one machine since 0.1.5 (Lenovo IdeaPad 5 14ITL05, macOS 15.8.4, [issue 2](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/2)) |
| Other Alder and Raptor Lake, Rocket Lake | not tested |

A GPU is marked as working only after someone has run it. [Tell us about yours](CONTRIBUTING.md), also when it failed:
**Send report…** in the app, or `bash tools/report.sh > report.txt`.

## Known issues

The problems we know about are listed in [KNOWN-ISSUES.md](KNOWN-ISSUES.md). Read it before you open an issue.

## Build from source

[g15/compilar](g15/compilar) has the order. Briefly: `g15/compilar/fontes.sh` fetches the sources at the pinned
revisions, `build/build_xegfx.sh` and the other `build/build_*.sh` build the kexts, plugin and translator,
`g15/compilar/mesa.sh` builds Mesa and libdrm with the patches in `userland/`, and `tools/release.sh <version>` makes
the zip from a tested package. More in [CONTRIBUTING](CONTRIBUTING.md).

## Credits

[watchthelight](https://github.com/watchthelight) (WTLIntelGfx), [gupaixao](https://github.com/gupaixao) (the G15 port and
installer), [samwu07](https://github.com/samwu07), [Fromnowon](https://github.com/Fromnowon),
[GeekAudio](https://github.com/GeekAudio), [NullMoth Systems](https://github.com/nullmoth/nvidia-macos-driver),
[acidanthera](https://github.com/acidanthera/WhateverGreen), b00t0x (the WhateverXe sandbox hook behind XeGfxWebKit),
[ClaudevanAndrade](https://github.com/ClaudevanAndrade) (found why the installer left Apple kexts out, issue 5; HDMI on Tiger
Lake, proposed in issue 11) and [rodgod-rr](https://github.com/rodgod-rr). More in the [upstream README](docs/README-WTLIntelGfx.md). Third-party code:
NullMoth (Metal plugin, accelerator and AGDC kexts), Mesa and libdrm, drm-kmod, Linux i915, FreeBSD LinuxKPI,
metal2vulkan, Intel GuC/HuC firmware.

## License

Free, with the source code included. It cannot be sold or used commercially.

- Own code: BSD 2-Clause ([LICENSE](LICENSE)).
- Metal plugin, accelerator and AGDC kexts: **PolyForm Noncommercial 1.0.0** (NullMoth), so the driver as a whole cannot be used commercially.
- `translator/`: LGPL-3.0-or-later, from metal2vulkan.
- Mesa, libdrm, drm-kmod, LinuxKPI: their own licenses. Intel firmware: Intel's redistribution license.

Folder by folder in [NOTICE](NOTICE).
