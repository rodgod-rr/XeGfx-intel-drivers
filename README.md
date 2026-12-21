# XeGfx Intel Graphics Driver for macOS

A Metal driver for Intel integrated GPUs that macOS does not support (Tiger Lake and newer), for OpenCore PCs and
laptops. Linux's i915 driver runs inside the macOS kernel, and Metal goes through Mesa's Vulkan driver for Intel (ANV).
It replaces WhateverXe and Apple's `AppleIntelTGLGraphics`. Kernel extensions, Metal plugin, shader translator and video
decoder are all in this repository.

It is developed on a Dell G15 5530 (Raptor Lake-HX, `8086:a78b`). That is the only machine it has been tested on, so
other GPUs may have problems nobody has found yet. The driver itself is generic. Everything specific to that laptop is
in [`g15/`](g15/). It continues [gupaixao/xegfx-g15-5530](https://github.com/gupaixao/xegfx-g15-5530), which is built on
[watchthelight-labs/WTLIntelGfx](https://github.com/watchthelight-labs/WTLIntelGfx).

> **Research code.** It can panic or leave the screen black. Try it from a separate boot entry and keep a way back.

- Changes: [CHANGELOG.md](CHANGELOG.md). Downloads: the [releases page](https://github.com/rodgod-rr/XeGfx-intel-drivers/releases)
- Known problems: [below](#known-issues)
- Installing: [docs/INSTALL.md](docs/INSTALL.md)
- How it works: [docs/HOW-IT-WORKS.md](docs/HOW-IT-WORKS.md)
- Contributing and test reports: [CONTRIBUTING.md](CONTRIBUTING.md)

| | |
|---|---|
| macOS | 26 Tahoe, x86_64 (built and tested on 26.7.3, 25G342) |
| GPUs | Intel Xe (gfx 12) iGPUs from Tiger Lake on; tested only on Raptor Lake-HX `a78b` |
| Metal | through ANV (Mesa's Vulkan driver), with NullMoth's Metal plugin and translator |
| Video | H.264, HEVC (Main, Main 10), VP9 and AV1 (Main, 8 and 10 bit) decoding on the Intel video engine, through VideoToolbox (no encoding yet). AV1 film grain is not added: this GPU generation's video engine has no film grain synthesis. In Safari it needs XeGfxWebKit |
| Display | built-in panel with every refresh rate, vblank and brightness; screen power saving (PSR1, DC5/DC6) |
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
| VideoToolbox decoder | `/Library/GPUBundles/nvmtl-xe/libnmxvt.dylib` | `video/` |
| GuC and HuC firmware | inside `XeGfx.kext` | Intel, unmodified (linux-firmware `i915/`) |
| Safari's GPU process (video in Safari) | `XeGfxWebKit.kext`, loaded by OpenCore after Lilu | `kexts/XeGfxWebKit` |

The kexts are separate from the NVIDIA driver's: they have their own names, sysctls and Metal device class, and their own
plugin folder and app list (`/Library/GPUBundles/nvmtl-xe-allow.txt`). With NullMoth installed, its files stay as they are.

## Install

Step by step in [docs/INSTALL.md](docs/INSTALL.md). In short: the kexts match only a fake device ID (`ffff`), so on a
normal boot none of them takes the GPU. A second OpenCore EFI on a USB stick gives the iGPU that ID and adds
`xegfxboot=1`. If you boot without the stick, nothing changes.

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

Do not run `spindump` or `stackshot` while the driver is loaded: they have panicked a G15.

### Boot arguments

| Boot-arg | Effect |
|---|---|
| `xegfxboot=1` | required: the core and the panel start only with it |
| `xegfxdual` | dual GPU: absent = automatic (on when another GPU has a Metal driver), `0` = off, `1` = on |
| `xeintelfbpower=<bits>` | screen power saving at boot, the same bits as `debug.xefb_power` (CHANGELOG 0.1.1); 249881 on the G15 |
| `-xegfxnoflip` | copies each composited frame to the panel instead of scanning it out directly (the default before 0.1.3) |
| `-xegfxnochunk` | allocates GPU object pages one at a time, as before 0.1.3 |
| `xegfxvideo=0` | turns off the Intel video decoder |
| `-xegfxnovp9` | does not report VP9 as a hardware decoder |
| `-xegfxwebkitoff` | turns off XeGfxWebKit |
| `-xeintelfbnomodes`, `-xeintelfbnobl`, `-xeintelfboff` | only the firmware's mode / no brightness control / Apple's basic framebuffer |

More in [docs/INSTALL.md](docs/INSTALL.md).

## Dual GPU

On a laptop with an Intel iGPU and an NVIDIA GPU, XeGfx runs next to NullMoth's NVIDIA driver, as on Windows. The Intel GPU
drives the panel and composites the desktop. An app that picks the NVIDIA GPU draws there, and the Intel GPU shows its
frames. The NVIDIA GPU sleeps (GC6) when no app uses it, and sleep and wake work with both drivers loaded. This needs
no change to NullMoth. The Intel device reports itself as the low-power one, as on Apple's dual-GPU Macs. The Intel
video decoder ranks above NVIDIA's, so playing a video does not wake the NVIDIA GPU.

## Which GPUs

| GPU | Status |
|---|---|
| Raptor Lake-HX `a78b` | **works on one machine** (Dell G15 5530, macOS 26) |
| Meteor Lake, Arrow Lake | not tested here; [WTLIntelGfx reports](docs/README-WTLIntelGfx.md) working desktops |
| Other Raptor Lake-S/HX, Alder Lake-S, Tiger Lake | not tested; same GuC firmware as the release zip |
| Alder Lake-P, Raptor Lake-P | not tested; need another firmware file and a build from source |

A GPU is marked as working only after someone has run it. [Tell us about yours](CONTRIBUTING.md), also when it failed:
`bash tools/report.sh > report.txt`.

## Known issues

Seen on the G15 with 0.1.3 and 0.1.4.

| Area | Problem |
|---|---|
| Window animations | Maximizing and restoring windows no longer stutters, but runs at 25-40 frames per second, not 60. The limit is WindowServer's composition on the GPU: about 5 full-screen render passes per command buffer, which is heavy for a 16 EU GPU. Reduce transparency (Accessibility → Display) helps a little. |
| Display | After waking from sleep, a stripe or a wrong picture sometimes shows for one frame. |
| Boot | At the end of the Apple logo, the progress bar jumps back to half for about half a second before the desktop. |
| Sleep | Sleep and wake work (menu, lid, keyboard, trackpad), but the chipset does not reach its lowest sleep state (SLP_S0), so sleep uses more battery than on Windows. |
| Dual GPU | Chromium-based (Electron) apps, Core ML and Vision still choose the NVIDIA GPU and keep it awake. On the G15 they are listed as denied in NullMoth's `nvmtl-allow.txt`. Cause not found. |
| Animated Memoji | With an animated Memoji as the account picture, `SecurityAgent` (login) and `loginwindow` (wake, which logs the user out) can crash in VFX/AvatarKit: the shader translator refuses its compute stage-in layout. Use a static photo, and add `-SecurityAgent` and `-loginwindow` before `!*` in `/Library/GPUBundles/nvmtl-xe-allow.txt` ([#1](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/1)). |
| Discord 2.0 | Its window does not open: the shader translator refuses `path_tile_vertex` (a two-integer struct read as a `float2`). Denying it in `nvmtl-xe-allow.txt` does not help, since it needs a Metal device ([#1](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/1)). |
| WebGL terminals (Claude, probably other Electron apps with xterm.js) | Opening the first terminal turns the window grey for a moment and the terminal white; it then recovers by itself. The shader translator refuses a fragment shader that picks one of 16 textures (`air.sample_texture_2d`: "texture operand is a pointer placeholder"), so the WebGL context is lost. |
| Scrolling | Scrolling in browsers and lists can feel less smooth than it should. A higher GPU clock alone does not fix it; the time goes to the CPU side of composition ([#1](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/1)). |
| NVIDIA only (iGPU off for the display) | The panel is then driven by NullMoth, not by XeGfx: System Settings offers only 3 resolutions, only 120 and 60 Hz (XeGfx has 5 sizes and also 90 and 48 Hz), and there is no brightness control. |
| Vision | Text recognition on the GPU is sometimes wrong. Cause not found. |
| First start | The first time an app or web page draws something new, its shaders are translated and compiled, so it can take a few seconds and heat the CPU. After that they come from the disk caches. |
| Signing | Release binaries are signed ad hoc. With AMFI fully on, the Metal plugin does not load and the screen may stay black. |
| Testing | Only two machines are known to run this driver: the Dell G15 5530 (`a78b`) and an ASUS Vivobook 15 X1504ZA (`46a8`). |

## Build from source

[g15/compilar](g15/compilar) has the order. Briefly: `g15/compilar/fontes.sh` fetches the sources at the pinned
revisions, `build/build_xegfx.sh` and the other `build/build_*.sh` build the kexts, plugin and translator,
`g15/compilar/mesa.sh` builds Mesa and libdrm with the patches in `userland/`, and `tools/release.sh <version>` makes
the zip from a tested package. More in [CONTRIBUTING](CONTRIBUTING.md).

## Credits

[watchthelight](https://github.com/watchthelight) (WTLIntelGfx), [gupaixao](https://github.com/gupaixao) (the G15 port and
installer), [samwu07](https://github.com/samwu07), [Fromnowon](https://github.com/Fromnowon),
[GeekAudio](https://github.com/GeekAudio), [NullMoth Systems](https://github.com/nullmoth/nvidia-macos-driver),
[acidanthera](https://github.com/acidanthera/WhateverGreen), b00t0x (the WhateverXe sandbox hook behind XeGfxWebKit) and
[rodgod-rr](https://github.com/rodgod-rr). More in the [upstream README](docs/README-WTLIntelGfx.md). Third-party code:
NullMoth (Metal plugin, accelerator and AGDC kexts), Mesa and libdrm, drm-kmod, Linux i915, FreeBSD LinuxKPI,
metal2vulkan, Intel GuC/HuC firmware.

## License

Free, with the source code included. It cannot be sold or used commercially.

- Own code: BSD 2-Clause ([LICENSE](LICENSE)).
- Metal plugin, accelerator and AGDC kexts: **PolyForm Noncommercial 1.0.0** (NullMoth), so the driver as a whole cannot be used commercially.
- `translator/`: LGPL-3.0-or-later, from metal2vulkan.
- Mesa, libdrm, drm-kmod, LinuxKPI: their own licenses. Intel firmware: Intel's redistribution license.

Folder by folder in [NOTICE](NOTICE).
