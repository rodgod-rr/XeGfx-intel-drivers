# XeGfx-intel-drivers

Linux's Intel i915 driver running inside the macOS kernel, for Intel integrated GPUs that macOS does not support. Metal goes through Mesa's Vulkan driver (ANV). It replaces WhateverXe and Apple's `AppleIntelTGLGraphics`; it does not sit on top of them.

It is developed on one machine, a Dell G15 5530 (Raptor Lake-HX, `8086:a78b`), but it is **not meant for that laptop only**: fixes go in the common code, and what belongs to one machine stays in its own folder ([`g15/`](g15/)). Other Intel GPUs need testers.

This repository continues [gupaixao/xegfx-g15-5530](https://github.com/gupaixao/xegfx-g15-5530), which is built on [watchthelight-labs/WTLIntelGfx](https://github.com/watchthelight-labs/WTLIntelGfx). Their full commit history is kept here.

> **Research code.** This driver can panic or leave a black screen. Do not install it on a macOS volume you depend on, and have a way back (a second boot entry, Recovery) before the first try.

## Try it

[Releases](https://github.com/rodgod-rr/XeGfx-intel-drivers/releases) have a zip with the kexts and the Metal plugin. It installs beside your daily drivers and runs only when you boot a separate test EFI from a USB stick: [docs/INSTALL.md](docs/INSTALL.md). To build it yourself, start at [g15/compilar](g15/compilar) and [CONTRIBUTING](CONTRIBUTING.md).

## Which GPUs

| GPU | From this repository |
|---|---|
| Raptor Lake-HX `a78b` | **works on one machine**: desktop, Metal, 120 Hz panel (Dell G15 5530, macOS 26, since 16 Dec 2026) |
| Meteor Lake, Arrow Lake | not tested here; [WTLIntelGfx reports](docs/README-WTLIntelGfx.md) working desktops with its own builds |
| Other Raptor Lake-S/HX, Alder Lake-S, Tiger Lake | not tested; same GuC firmware as the release zip, so the easiest ones to try |
| Alder Lake-P, Raptor Lake-P | not tested; need another firmware file and a build from source |

A GPU moves to "works" only after someone ran it and reported it. [Tell us about yours](CONTRIBUTING.md), also when it failed.

## Where it stands

On the Dell G15 5530, built from this repository:

| | |
|---|---|
| Desktop drawn by the iGPU, Metal 3 | works |
| Internal panel at 120 Hz with a real vblank interrupt | works |
| Brightness | works; the lowest step stays visible (about 5 %) |
| Refresh rates (120, 90, 60, 48 Hz) and scaled resolutions | work |
| Full screen Metal animation | 120 fps; about 85 fps in a window |
| Minimize and restore animations | about 65 fps, on a calm desktop |
| First minutes after a cold boot | slow: shaders are being translated |
| Text recognition (Vision) on the GPU | sometimes wrong without an error, cause unknown |
| Video playback | full screen QuickTime works, decoded by the CPU |
| Hardware video decode and encode | none |
| Sleep and wake | from the menu, with the lock screen at wake (G15, 0.1.1); the lid does not sleep yet. The PCH does not reach SLP_S0 |
| Screen power | PSR1, DC5/DC6 and DC9 with `xeintelfbpower` (off by default): PC10 with the screen lit and still on the G15 |
| NVIDIA GPU, HDMI | off during these tests |
| GPU hang from [WhateverXe #239](https://github.com/b00t0x/WhateverXe/issues/239) | not seen in one 10 minute reproducer run |
| `spindump` / `stackshot` | panicked gupaixao's machine twice, cause unknown |

The display code takes its modes from the panel's EDID and its limits from what the firmware left running, not from a list of machines. Brightness also needs a `PNLF` device in ACPI (the usual `SSDT-PNLF`).

Results from other Intel machines are welcome, good or bad: run `bash tools/report.sh > report.txt` and open a [test report](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/new/choose).

What to test next, and in which order: [docs/ROTEIRO.md](docs/ROTEIRO.md) (Portuguese).

## What is here

| Path | Content |
|---|---|
| `shim/`, `xkpi/`, `kext/` | `XeGfx.kext`: i915, LinuxKPI and the FreeBSD kernel API on XNU |
| `kexts/` | Metal accelerator, framebuffer and AGDC kexts |
| `plugin/`, `translator/` | Metal plugin (Metal to Vulkan) and shader translator |
| `userland/` | Mesa ANV and libdrm: patches and build scripts |
| `build/`, `tools/`, `harness/` | build and link checks |
| [`g15/`](g15/) | profile of the Dell G15 5530: USB test boot, staged start, packaging, measuring tools (Portuguese) |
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
- [Fromnowon](https://github.com/Fromnowon): the analysis of the window animations ([WTLIntelGfx #30](https://github.com/watchthelight-labs/WTLIntelGfx/issues/30)) behind the descriptor set cache and the queue priority.
- [NullMoth Systems](https://github.com/nullmoth/nvidia-macos-driver): faster translation of the Core Animation shaders (`ce9fe2a`) and one surface mark per commit (`b7e8013`), ported here.
- [GeekAudio](https://github.com/GeekAudio): the WindowServer queue priority ([NullMoth PR 739](https://github.com/nullmoth/nvidia-macos-driver/pull/739)).
- [acidanthera](https://github.com/acidanthera/WhateverGreen): the backlight curve, from WhateverGreen.
- [rodgod-rr](https://github.com/rodgod-rr): this repository.

The upstream README credits [many more testers and related projects](docs/README-WTLIntelGfx.md).

Third-party code: [NullMoth](https://github.com/nullmoth/nvidia-macos-driver) (Metal plugin, accelerator and AGDC kexts), [Mesa](https://gitlab.freedesktop.org/mesa/mesa) and libdrm, [drm-kmod](https://github.com/freebsd/drm-kmod), Linux i915, FreeBSD LinuxKPI, [metal2vulkan](https://github.com/steelbrain/metal2vulkan), Intel GuC/HuC firmware.

## License

Mixed, by folder: see [NOTICE](NOTICE). The project's own code is BSD 2-Clause ([LICENSE](LICENSE)), but the Metal plugin and the accelerator kexts are **PolyForm Noncommercial 1.0.0**, so the driver as a whole cannot be used commercially. The translator is LGPL-3.0. Changes keep the license of the folder they touch.
