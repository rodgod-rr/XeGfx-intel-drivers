# XeGfx on the Dell G15 5530

Linux's Intel i915 driver running inside the macOS kernel, for the Raptor Lake-HX iGPU (`8086:a78b`) of the Dell G15 5530. Metal goes through Mesa's Vulkan driver (ANV). It replaces WhateverXe and Apple's `AppleIntelTGLGraphics`; it does not work alongside them.

This repository continues [gupaixao/xegfx-g15-5530](https://github.com/gupaixao/xegfx-g15-5530), which is built on [watchthelight-labs/WTLIntelGfx](https://github.com/watchthelight-labs/WTLIntelGfx). Their full commit history is kept here.

> **Research code. Nothing has been built or tested from this repository yet.** The results below are gupaixao's, from one machine on one day. This driver can panic or leave a black screen. Do not install it on a macOS volume you depend on.

## Where it stands

Reported by gupaixao on 10 Dec 2026: G15 5530, i5-13450HX, macOS 26.7.3 (25G342), OpenCore.

| | |
|---|---|
| Desktop drawn by the iGPU, Metal 3 | works |
| Internal panel at 120 Hz with a real vblank interrupt | works |
| Brightness | works |
| Scrolling | about 37 fps |
| Hardware video decode and encode | none |
| Sleep and wake | not implemented as far as known, not tested |
| NVIDIA GPU, HDMI | off (`-nvoff`) |
| GPU hang from [WhateverXe #239](https://github.com/b00t0x/WhateverXe/issues/239) | not seen in about 6 hours of use; no reproducer result published |
| `spindump` / `stackshot` | panicked the machine twice, cause unknown |

What to test next, and in which order: [docs/ROTEIRO.md](docs/ROTEIRO.md) (Portuguese).

## What is here

| Path | Content |
|---|---|
| `shim/`, `xkpi/`, `kext/` | `XeGfx.kext`: i915, LinuxKPI and the FreeBSD kernel API on XNU |
| `kexts/` | Metal accelerator, framebuffer and AGDC kexts |
| `plugin/`, `translator/` | Metal plugin (Metal to Vulkan) and shader translator |
| `userland/` | Mesa ANV and libdrm: patches and build scripts |
| `build/`, `tools/`, `harness/` | build and link checks |
| `docs/` | [how it works](docs/HOW-IT-WORKS.md), [upstream README](docs/README-WTLIntelGfx.md), roadmap |
| [`package/`](package/) | gupaixao's installer, restore scripts and patches |

**Do not run `package/install.sh` on your daily system.** It changes the running macOS volume, not only the EFI you point it at: it moves Apple's `AppleIntelTGL*` kexts aside, rebuilds the auxiliary kernel collection, lowers SIP and AMFI protection and adds a LaunchDaemon that can reboot the machine.

## Git layout

`main` joins gupaixao's two unrelated branches: `source` (the driver, on top of WTLIntelGfx `137618a`) at the root, and `main` (the installer) under `package/`. To follow the original projects:

```sh
git remote add upstream https://github.com/watchthelight-labs/WTLIntelGfx.git
git remote add gupaixao https://github.com/gupaixao/xegfx-g15-5530.git
```

Fixes that are not specific to this laptop belong in WTLIntelGfx.

## Contributors

- [watchthelight](https://github.com/watchthelight): WTLIntelGfx, the driver this is built on.
- [samwu07](https://github.com/samwu07): moving the boot framebuffer out of the GuC area (WTLIntelGfx).
- [gupaixao](https://github.com/gupaixao): the Dell G15 5530 port: bring-up on `a78b`, native boot, vblank, backlight, submission and compositor fixes, installer.
- [rodgod-rr](https://github.com/rodgod-rr): this repository.

The upstream README credits [many more testers and related projects](docs/README-WTLIntelGfx.md).

Third-party code: [NullMoth](https://github.com/nullmoth/nvidia-macos-driver) (Metal plugin, accelerator and AGDC kexts), [Mesa](https://gitlab.freedesktop.org/mesa/mesa) and libdrm, [drm-kmod](https://github.com/freebsd/drm-kmod), Linux i915, FreeBSD LinuxKPI, [metal2vulkan](https://github.com/steelbrain/metal2vulkan), Intel GuC/HuC firmware.

## License

Mixed, by folder: see [NOTICE](NOTICE). The project's own code is BSD 2-Clause ([LICENSE](LICENSE)), but the Metal plugin and the accelerator kexts are **PolyForm Noncommercial 1.0.0**, so the driver as a whole cannot be used commercially. The translator is LGPL-3.0. Changes keep the license of the folder they touch.
