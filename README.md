# XeGfx-intel-drivers

Linux's Intel i915 driver running inside the macOS kernel, for Intel integrated GPUs that macOS does not support. Metal goes through Mesa's Vulkan driver (ANV). It replaces WhateverXe and Apple's `AppleIntelTGLGraphics`.

It is developed on a Dell G15 5530 (Raptor Lake-HX, `8086:a78b`), but the driver is generic: what belongs to that laptop stays in [`g15/`](g15/). It continues [gupaixao/xegfx-g15-5530](https://github.com/gupaixao/xegfx-g15-5530), built on [watchthelight-labs/WTLIntelGfx](https://github.com/watchthelight-labs/WTLIntelGfx).

> **Research code.** It can panic or leave a black screen. Try it from a separate boot entry and keep a way back.

## Try it

[Releases](https://github.com/rodgod-rr/XeGfx-intel-drivers/releases) have a zip with the kexts and the Metal plugin. It installs beside your daily drivers and runs only from a test EFI on a USB stick: [docs/INSTALL.md](docs/INSTALL.md). Building: [g15/compilar](g15/compilar) and [CONTRIBUTING](CONTRIBUTING.md).

## Dual GPU

On a laptop with an Intel iGPU and an NVIDIA GPU, XeGfx runs beside [NullMoth's NVIDIA driver](https://github.com/nullmoth/nvidia-macos-driver), as on Windows: the Intel GPU drives the panel and composites the desktop, an app that picks the NVIDIA GPU draws there and its frames are shown by the Intel GPU, and the NVIDIA GPU sleeps (GC6) when no app uses it. Sleep and wake work with both loaded.

This is our own work in this repository. It needs no new NullMoth release: both drivers keep their own names (sysctls, Metal device class), and the Intel device reports itself as the low-power one, as on Apple's dual-GPU Macs.

| Boot-arg | Effect |
|---|---|
| `xegfxdual` absent | automatic: on when another GPU has a Metal driver, off otherwise |
| `xegfxdual=0` | off: for a PC or laptop with the Intel GPU only, or to compare |
| `xegfxdual=1` | on |

## Which GPUs

| GPU | Status |
|---|---|
| Raptor Lake-HX `a78b` | **works on one machine** (Dell G15 5530, macOS 26) |
| Meteor Lake, Arrow Lake | not tested here; [WTLIntelGfx reports](docs/README-WTLIntelGfx.md) working desktops |
| Other Raptor Lake-S/HX, Alder Lake-S, Tiger Lake | not tested; same GuC firmware as the release zip |
| Alder Lake-P, Raptor Lake-P | not tested; need another firmware file and a build from source |

A GPU moves to "works" only after someone ran it. [Tell us about yours](CONTRIBUTING.md), also when it failed: `bash tools/report.sh > report.txt`.

## Where it stands (G15)

| | |
|---|---|
| Desktop, Metal, 120 Hz panel with vblank, brightness, refresh rates | work |
| Screen power (PSR1, DC5/DC6, DC9) | `xeintelfbpower`, off by default: PC10 with the screen lit |
| Sleep and wake | menu, lid, keyboard and trackpad, with the lock screen; the PCH does not reach SLP_S0 |
| Dual GPU with NullMoth | works (0.1.2) |
| Hardware video decode and encode | none; full screen playback decoded by the CPU |
| Text recognition (Vision) on the GPU | sometimes wrong, cause unknown |

Roadmap: [docs/ROTEIRO.md](docs/ROTEIRO.md) (Portuguese). How it works: [docs/HOW-IT-WORKS.md](docs/HOW-IT-WORKS.md).

**Do not run `package/install.sh` on your daily system**: it moves Apple's kexts aside, rebuilds the auxiliary kernel collection, lowers SIP and AMFI and adds a LaunchDaemon that can reboot the machine.

## Credits

[watchthelight](https://github.com/watchthelight) (WTLIntelGfx), [gupaixao](https://github.com/gupaixao) (the G15 port and installer), [samwu07](https://github.com/samwu07), [Fromnowon](https://github.com/Fromnowon), [GeekAudio](https://github.com/GeekAudio), [NullMoth Systems](https://github.com/nullmoth/nvidia-macos-driver), [acidanthera](https://github.com/acidanthera/WhateverGreen) and [rodgod-rr](https://github.com/rodgod-rr). More in the [upstream README](docs/README-WTLIntelGfx.md). Third-party code: NullMoth (Metal plugin, accelerator and AGDC kexts), Mesa and libdrm, drm-kmod, Linux i915, FreeBSD LinuxKPI, metal2vulkan, Intel GuC/HuC firmware.

## License

Mixed, by folder: see [NOTICE](NOTICE). Own code BSD 2-Clause ([LICENSE](LICENSE)); the Metal plugin and accelerator kexts are **PolyForm Noncommercial 1.0.0**, so the driver as a whole cannot be used commercially; the translator is LGPL-3.0.
