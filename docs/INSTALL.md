# Trying a release

**Research code.** A panic or a black screen is possible. Keep a way back that does not depend on this driver: your normal OpenCore EFI on the disk, untouched, plus Recovery.

The idea is to keep your daily drivers as they are. The kexts in the zip match only the fake device ID `ffff`, so on a normal boot none of them takes the GPU. A second EFI, on a USB stick, gives the iGPU that ID. No stick, no XeGfx.

**The app does steps 1 and 2 for you.** [XeGfx Setup](APP.md) prepares the stick and installs the driver, except the `NVRAM` > `Delete` row on your normal EFI. This page is the manual way, and explains what the app changes.

## What you need

- macOS 26 (built and tested on 26.7.3, 25G342; users also report 26.7.4, 25G429, and 26.7.5, 25G450) and an Intel iGPU from Tiger Lake on. This build was tested on the Dell G15 5530 (`8086:a78b`); an earlier one also works on an Alder Lake laptop (`8086:46a8`).
- Firmware: from 0.1.5 the kext carries the GuC of every family from Tiger Lake to Arrow Lake. Nothing to add.
- A way for AMFI to accept the binaries. They are signed ad hoc, so with AMFI fully on the Metal plugin does not load and the screen may stay black. XeGfx Setup can sign them with a key made on your Mac, so that AMFI stays on: see [APP.md](APP.md#run-the-driver-with-amfi-on). Loading third party kexts also has to be allowed in SIP. This guide does not change either for you.
- At least one third party kext already in `/Library/Extensions`: the installer compares with the existing auxiliary kernel collection and stops if there is none.
- For brightness: a `PNLF` device in ACPI (the usual `SSDT-PNLF`).

## 1. Test EFI on a USB stick

Copy your working EFI to a FAT32 stick, then change the copy only (except the last row):

| Where | Change |
|---|---|
| `DeviceProperties` > `PciRoot(0x0)/Pci(0x2,0x0)` | only `device-id` = `FFFF0000` (data). Remove `AAPL,ig-platform-id` and the framebuffer properties |
| `Kernel` > `Add` | disable WhateverGreen, WhateverXe, NootedBlue and XeGuC. For P and E cores use [IntelHybridCores](https://github.com/rodgod-rr/IntelHybridCores) in place of CpuTopologyRebuild |
| `Kernel` > `Block` | `com.apple.iokit.IONDRVSupport` must not be blocked |
| `DeviceProperties` > the NVIDIA GPU (laptops with two GPUs) | `AAPL,iokit-ignore-ndrv` = `01000000` (data), when the NVIDIA GPU has no driver: otherwise Apple's generic framebuffer takes it and sleep waits 30 s with no lock screen |
| `boot-args` | add `-xegfxteste xegfxboot=1`; remove the arguments of the kexts above. With an NVIDIA GPU on the NullMoth driver, add `-nvoff nvfb=0 nvaccel=0` |
| `NVRAM` > `Delete` | list `boot-args` on **both** EFIs, or the normal boot inherits the stick's |

## 2. Install, on the normal boot

```sh
shasum -a 256 -c XeGfx-<version>.zip.sha256
unzip XeGfx-<version>.zip && cd XeGfx-<version>
sudo bash instalar.sh ensaio             # builds the new collection in a temporary folder, installs nothing
sudo ADHOC=1 bash instalar.sh instalar   # ADHOC=1: you know your AMFI setup accepts ad hoc signatures
```

It backs up the auxiliary kernel collection, copies four kexts and the Metal plugin, and checks that every kext you already had is still in the new collection. Two kexts of an older port, `NMXGPU` and `NMXAccel`, are moved aside if present. Messages are in Portuguese. It refuses to run on the test boot.

## 3. Boot the stick

The first start after installing, and after every update, is slow while the shaders are compiled again; so is the first use of each app. Later starts use the disk caches. If the screen stays black, hold the power button and start without the stick.

## Video in Safari

Safari's GPU process refuses to map the Metal plugin, so there Safari decodes video on the CPU. `optional/XeGfxWebKit.kext`
in the zip lets that process map our files, and no others. It needs Lilu. Add it to the stick's EFI only
(`EFI/OC/Kexts`, and a `Kernel` > `Add` entry after Lilu), never to your daily EFI. To turn it off: `-xegfxwebkitoff`.
It needs OpenCore 1.0.5 or newer on macOS 26 (tested with 1.0.8). The copies in 0.1.4 and 0.1.5 are refused with `Invalid Parameter`
by every OpenCore version; use the one from 0.1.3 or from a later version.

## Display mux (beta)

For a laptop with a display mux, its firmware in hybrid mode, and NullMoth 3.3 to 3.4.1 already installed. Tested on one laptop. Save your work first.

1. Install the two kexts, in the folder of the zip. XeGfx Setup does the same in its **Mux Switch** tab.

   ```sh
   sudo ADHOC=1 bash instalar.sh mux        # or ASSINA=<your signing script>, as in step 2
   ```

   Only the programs inside `NVRM.kext` and `NVRMFB.kext` change. If macOS says the extensions were updated, allow them and restart. After a NullMoth update, run it again.
2. Add `xegfxmux=1 nvfbmuxpanel=1 nvrmmux=1 nvrmacpibl=1` to the boot arguments, on the USB stick first: `nvrmacpibl=1` stops some laptops from starting. Without the last two the panel has a picture there, but no light.
3. Restart, then use the **Mux Switch** tab or `sudo /Library/XeGfx-G15/xegfx-mux nvidia`.

To undo: `sudo bash /Library/XeGfx-G15/instalar.sh mux-voltar`, and restart. If the Mac does not start, start it from your stick or add `-nvoff` first.
These kexts are changed copies under the PolyForm Noncommercial licence, not made or supported by NullMoth: tell us, not them, about a problem.

## Going back

`sudo bash instalar.sh voltar` takes everything out and rebuilds the collection. From Recovery: `bash "/Volumes/<data volume>/Library/XeGfx-G15/instalar.sh" voltar "/Volumes/<data volume>"`.

## Tell us how it went

**Send report…** in the app, or `bash report.sh > report.txt`, on the test boot, then open a [test report](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/new/choose). It leaves out serial numbers, UUIDs and user names; read it before you post it. A failure is as useful as a success.

Do not run `spindump` or `stackshot` with the driver loaded: they panicked another G15.

| Boot argument | Effect |
|---|---|
| `-xeintelfbnomodes` | only the firmware's resolution and refresh rate |
| `xegfxmux=1` | **beta, needs more testing (tested on one laptop, a Dell G15 5530).** Laptops with a display mux, with the firmware set to hybrid: moves the built-in panel to the NVIDIA GPU and back while macOS runs. `sudo /Library/XeGfx-G15/xegfx-mux nvidia` moves it and asks for a number shown on the screen: only then the panel stays there, otherwise it comes back by itself. `sudo /Library/XeGfx-G15/xegfx-mux intel` brings it back, `/Library/XeGfx-G15/xegfx-mux status` says where it is, and a restart always begins on the Intel GPU. A panel that is dark there for 20 seconds with the display on is taken back. It needs the two NullMoth kexts in the zip and three more boot arguments: see [Display mux](#display-mux-beta). With the official 3.4.1 the command says so and changes nothing. By hand: `sudo sysctl debug.xefb_mux=1` (panel power and link off) or `2` (link left on) lets the panel go, `0` takes it back; it comes back by itself after `debug.xefb_mux_back` seconds (20). `3` and `4` do the same and also move the mux, through the ACPI methods `MXDS` and `MXDM` that NVIDIA defines (Advanced Optimus and similar). `debug.xefb_mux_info` says how it went, and `ioreg -l \| grep XeFBMuxSwitch` whether a mux was found and where it points. The firmware setting itself is never changed. **Save your work before the first try.** If you test it, tell us in an issue: the laptop, both GPUs, the output of `status` and what you saw |
| `xegfxboost=1` | raises the GPU's minimum clock while the desktop's frames are late, and lowers it 200 ms after the last one (off by default). A value above 1 is also a limit in ms: a load that stays late for longer, such as a video, gets no higher clock until it ends. Without a restart: `sudo sysctl debug.xeaccel_boost=1`, `debug.xeaccel_boost_max_ms` |
| `xegfxpm=1` | takes the GPU down before a sleep and brings it up after it, for sleeps that cut its power (S3) and for wakes where the GPU is lost. Off by default; three Deep Idle sleeps and a maintenance wake on the test laptop so far, not tried with S3 or hibernation. `xegfxpm=2` also asks macOS for the GPU's PCI function in D3 once the display is in DC9; it works, but no gain is known yet. `sudo sysctl debug.xegfx_pm=1` (or `2`) does the same without a restart; `debug.xegfx_pm_test=2` tries it while awake; `debug.xegfx_pm_info` |
| `xeintelfbpipemisc=1` | the pipe rounds and keeps precision as Linux sets it, for banding in gradients on panels of 6 bits (display 12 and 13); `debug.xefb_pipe_misc` |
| `xeintelfbhidpi=1` | experimental: up to five desktops larger than the panel, shrunk to it by the display engine, so macOS can draw at 2x ("looks like 1600x900" on a 1080p panel). Tiger Lake and Alder/Raptor Lake-S, built-in panel only; reserves about 32 MB; the panel goes dark for a second or two when entering or leaving one |
| `xegfxagdc_fbcapex=0` | colour profile, Night Shift and gamma back on the GPU. By default the display engine applies them on Tiger, Rocket, Alder and Raptor Lake; try this if colours look wrong |
| `-xeintelfbnopipetiming` | no panel timing read from the display hardware when the EDID has none that fits |
| `-xeintelfbnobl` | no brightness control |
| `xeintelfbaux=1` | brightness for a panel that takes its level over the display cable (AUX) instead of a PWM signal, most OLED ones. Only looked for when the firmware left no PWM running; off by default, not confirmed yet |
| `xeintelfbblmin=<0-64>` | lowest brightness, in 1/255 (13 unless the firmware's table gives another) |
| `-xeintelfboff` | the panel stays on Apple's basic framebuffer |
| `xeintelfbpower=<bits>` | screen power settings at boot, as `debug.xefb_power` (see CHANGELOG 0.1.1); 249881 on the G15. Alder/Raptor Lake-P, U, H, N: 98304 turns the panel off during sleep; 229376 also uses DC9, which **works on two laptops so far** (Latitude 7430, `46a8`; ROG Zephyrus M16, `46a6`): try it only where sleep already works, and set it first with `sudo sysctl debug.xefb_power=229376`, which a restart undoes |
| `-xefbsleep` | **allows system sleep**: without it the framebuffer forbids it (`sleep forbidden` in the log). It also logs the sleep path and the IOGraphics handshake; `sysctl debug.xefb_sleep_info`. The laptop itself must be able to sleep: where S3 is missing or broken, the test laptop uses [S0ixStandby](https://github.com/labrouss/S0ixStandby) (Deep Idle; `ioreg -rd1 -c IOPMrootDomain \| grep DeepIdle` must show `Yes`). Keep `-xefbsleep` with it, and leave its `-s0ixgpureset` off. **A real S3 sleep is not supported yet**, even where it works: S3 cuts the GPU's power, and XeGfx does not start the GPU again after it (`Wake from Normal Sleep` in `pmset -g log`; Deep Idle says `Wake from Deep Idle`). The same goes for hibernation |
| `xegfxdual=0\|1` | dual-GPU mode (README): absent = automatic, 0 = off, 1 = on; `debug.xeaccel_dual` |
| `-xegfxnoflip` | copies each composited frame to the panel instead of scanning it out directly (0.1.3); `debug.xeaccel_iop_xe_flip` |
| `-xegfxnochunk` | GPU object pages one at a time, without the zeroed reserve (0.1.3); `debug.xegfx_vm_chunk`, `debug.xegfx_vm_pool` |
| `xegfxvideo=0` | no Intel video decoders or encoders |
| `-xegfxnovp9` | VP9 is not reported as a hardware decoder |
| `-xegfxwebkitoff` | XeGfxWebKit stays off (only when it is loaded) |
