# Trying a release

English · [简体中文](INSTALL.zh-CN.md)

**Research code.** A panic or a black screen is possible. Keep a way back that does not depend on this driver: your normal OpenCore EFI on the disk, untouched, plus Recovery.

The idea is to keep your daily drivers as they are. The kexts in the zip match only the fake device ID `ffff`, so on a normal boot none of them takes the GPU. A second EFI, on a USB stick, gives the iGPU that ID. No stick, no XeGfx.

**The app does steps 1 and 2 for you.** [XeGfx Setup](APP.md) prepares the stick and installs the driver, except the `NVRAM` > `Delete` row on your normal EFI. This page is the manual way, and explains what the app changes.

## What you need

- macOS 26 (built on 26.7.3, 25G342; tested on 26.7.3 and 26.7.5, 25G450; users also report 26.7.4, and Sequoia 15.8.3 and 15.8.4) and an Intel iGPU from Tiger Lake on. Each version is tested on the Dell G15 5530 (`8086:a78b`); the [list of GPUs](https://github.com/rodgod-rr/XeGfx-intel-drivers#which-gpus) has what users report on other machines.
- Firmware: from 0.1.5 the kext carries the GuC of every family from Tiger Lake to Arrow Lake. Nothing to add.
- A way for AMFI to accept the binaries. They are signed ad hoc, so with AMFI fully on the Metal plugin does not load and the screen may stay black. AMFIPass alone does not change that in any report so far. XeGfx Setup can sign them with a key made on your Mac, so that AMFI stays on: see [APP.md](APP.md#run-the-driver-with-amfi-on). Loading third party kexts also has to be allowed in SIP. This guide does not change either for you.
- At least one third party kext already in `/Library/Extensions`: the installer compares with the existing auxiliary kernel collection and stops if there is none.
- For brightness: a `PNLF` device in ACPI (the usual `SSDT-PNLF`).

## 1. Test EFI on a USB stick

Copy your working EFI to a FAT32 stick, then change the copy only (except the last row):

| Where | Change |
|---|---|
| `DeviceProperties` > `PciRoot(0x0)/Pci(0x2,0x0)` | only `device-id` = `FFFF0000` (data). Remove `AAPL,ig-platform-id` and the framebuffer properties |
| `Kernel` > `Add` | disable WhateverGreen, WhateverXe, NootedBlue and XeGuC. For P and E cores use [IntelHybridCores](https://github.com/rodgod-rr/IntelHybridCores) in place of CpuTopologyRebuild (macOS 26 only) |
| `Kernel` > `Block` | `com.apple.iokit.IONDRVSupport` must not be blocked |
| `DeviceProperties` > the NVIDIA GPU (laptops with two GPUs) | `AAPL,iokit-ignore-ndrv` = `01000000` (data), when the NVIDIA GPU has no driver: otherwise Apple's generic framebuffer takes it and sleep waits 30 s with no lock screen |
| `boot-args` | add `xegfxboot=1` (up to 0.3.0 also `-xegfxteste`); remove the arguments of the kexts above. With an NVIDIA GPU on the NullMoth driver, add `-nvoff nvfb=0 nvaccel=0` |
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

## GC6 for the NVIDIA GPU (beta)

For a laptop with an NVIDIA GPU on the NullMoth driver. **Off by default, and tested on two laptops.** With it the NVIDIA GPU sleeps (GC6) while no app uses it, and powers off where the laptop allows it. It wakes by itself; on the test laptop the first app that needs it waits about a second.

1. Install XeGfx 0.3.1 or newer, then the two kexts of step 1 of [Display mux](#display-mux-beta). The other steps there are not needed for this.
2. Add `nvrmgc6=1` to the boot arguments, on the USB stick first. Take out `nvrmdynpm`, `nvrtd3`, and what starts with `DynamicPowerManagement` in `nvregdwords`: they are older ways of asking for the same. XeGfx Setup does both in its **Mux Switch** tab.
3. Restart, and leave the NVIDIA GPU unused for a few minutes. The tab shows how it is; so does `ioreg -r -k NVRMGC6Status -d1 | grep NVRMGC6Status`.

What to expect:

- **Whether your laptop allows the power to be cut is known only after the first start with it.** Where it does not, the GPU sleeps in GC6 but stays powered, and saves less. `CutWhy` has the reason. `nvrmgc6=2` never cuts it, to compare.
- Opening an app can wake the GPU for a moment, even one that then uses the Intel GPU: NullMoth's Metal plugin starts the NVIDIA GPU when an app only lists the GPUs.
- NVIDIA's own code refuses GC6 for some GPUs. `State` is then `off`, and `Why` has the reason.
- **A start guard.** Each start with it counts as unconfirmed until the GPU slept and came back once, or the Mac was shut down or restarted in order. If the Mac hangs or loses power before that, the next start comes up without GC6, on purpose. It stays that way until you click **Try again…** in the tab, or run `sudo nvram nvrm-gc6-starts=%00` and restart. A hang later than that, such as one during the sleep of the Mac, is not seen by the guard: take the boot argument out.

To go back, take `nvrmgc6=1` out of the boot arguments and restart.

## If XeGfx stops starting by itself

XeGfx counts each start in NVRAM until the desktop has been up for three minutes, or until the Mac is shut down or restarted in order after about 10 seconds of desktop. A start that hung or lost power turns it off at the next one, which has no Metal (`stage 0 of 7`).
If that one stays up for three minutes, XeGfx tries once more by itself; if the new try fails too, it stays off until you clear the counts and restart:

`sudo nvram xegfx-boot-starts=%00; sudo nvram xeintelfb-starts=%00`

One variable per command: given both at once, `nvram` writes only the first. On some Macs it also says `Error creating CFTypeRef for value IONVRAM-SYNCNOW-PROPERTY`; the value is written all the same, and `nvram xegfx-boot-starts` shows it.

If macOS refuses the command, use **Reset NVRAM** in OpenCore. Do not leave these names in `NVRAM > Delete`: the counts would be cleared at every start, and nothing would turn XeGfx off after a start that hangs.

## If the whole Mac freezes

For a Mac that stops completely, with no panic report. This only records; it does not prevent the freeze.

1. Add `xegfxbox=2` to the boot-args and restart. Use the Mac as usual.
2. When it freezes, note the time and what still reacts (pointer, Caps Lock light, sound). **Wait two full minutes** before you hold the power button. It may restart by itself after one: that is the recorder's panic, and a good result.
3. Start the Mac again and, before another restart, run:

```bash
cd /Library/XeGfx-G15/logs && D=$(ls -d 2* | tail -2 | head -1) && zip ~/Desktop/xegfx-box.zip $D/box-*.txt $D/guarda.log $D/xegfx.log
```

4. Attach `xegfx-box.zip` to your issue, and the newest `.panic` file in `/Library/Logs/DiagnosticReports` if there is one from that time. Say whether you waited the two minutes.
5. Take `xegfxbox=2` out when you are done: it writes to the disk every second.

What it tells: lines that go on until the power was cut mean that programs still ran, and only the picture or the keyboard was gone. Lines that stop and a panic report that names `XeGfx box` mean that the kernel still ran and programs did not. Lines that stop and no report mean that no processor answered any more, which points below the driver's own code: power, sleep states, memory or another part of the machine.

## Going back

`sudo bash instalar.sh voltar` takes everything out and rebuilds the collection. From Recovery: `bash "/Volumes/<data volume>/Library/XeGfx-G15/instalar.sh" voltar "/Volumes/<data volume>"`.

## Tell us how it went

**Send report…** in the app, or `bash report.sh > report.txt`, on the test boot, then open a [test report](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/new/choose). It leaves out serial numbers, UUIDs and user names; read it before you post it. A failure is as useful as a success.

Do not run `spindump` or `stackshot` with the driver loaded: they panicked another G15.

| Boot argument | Effect |
|---|---|
| `-xeintelfbnomodes` | only the firmware's resolution and refresh rate |
| `xegfxmux=1` | **beta, needs more testing (tested on one laptop, a Dell G15 5530).** Laptops with a display mux, with the firmware set to hybrid: moves the built-in panel to the NVIDIA GPU and back while macOS runs. `sudo /Library/XeGfx-G15/xegfx-mux nvidia` moves it and asks for a number shown on the screen: only then the panel stays there, otherwise it comes back by itself. `sudo /Library/XeGfx-G15/xegfx-mux intel` brings it back, `/Library/XeGfx-G15/xegfx-mux status` says where it is, and a restart always begins on the Intel GPU. A panel that is dark there for 20 seconds with the display on is taken back. It needs the two NullMoth kexts in the zip and three more boot arguments: see [Display mux](#display-mux-beta). With the official 3.4.1 the command says so and changes nothing. By hand: `sudo sysctl debug.xefb_mux=1` (panel power and link off) or `2` (link left on) lets the panel go, `0` takes it back; it comes back by itself after `debug.xefb_mux_back` seconds (20). `3` and `4` do the same and also move the mux, through the ACPI methods `MXDS` and `MXDM` that NVIDIA defines (Advanced Optimus and similar). `debug.xefb_mux_info` says how it went, and `ioreg -l \| grep XeFBMuxSwitch` whether a mux was found and where it points. The firmware setting itself is never changed. **Save your work before the first try.** If you test it, tell us in an issue: the laptop, both GPUs, the output of `status` and what you saw |
| `nvrmgc6=1` | **beta, off by default, tested on two laptops.** The NVIDIA GPU sleeps while no app uses it, and powers off where the laptop allows it; `2` never cuts the power. It needs the two NullMoth kexts in the zip: see [GC6](#gc6-for-the-nvidia-gpu-beta) |
| `nvrmportd3=1` | only together with `nvrmgc6=1`: during a sleep of the Mac, the PCIe port above the NVIDIA GPU goes down too. It works on the G15, but no gain was measured |
| `xegfxboost=0` | turns off a step that is on by default since 0.3.1 (up to 0.3.0 it needs `xegfxboost=1`): the GPU's minimum clock goes up while the desktop's frames are late, and down 200 ms after the last one. A value above 1 keeps it on and is the limit in ms (10000 without it): a load that stays late for longer, such as a video, gets no higher clock until it ends. Without a restart: `sudo sysctl debug.xeaccel_boost=0`, `debug.xeaccel_boost_max_ms` |
| `xegfxpm=0` | turns off a step that is on by default since 0.3.1 (up to 0.3.0 it needs `xegfxpm=1`): the GPU is taken down before a sleep and brought up after it, for sleeps that cut its power (S3) and for wakes where the GPU is lost. Tried in Deep Idle on two laptops, a whole night with nine wakes on one of them. S3 is still being tested ([#39](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/39)); hibernation was not tried. `xegfxpm=2` also asks macOS for the GPU's PCI function in D3 once the display is in DC9; it works, but no gain is known yet. `sudo sysctl debug.xegfx_pm=0` (or `1`, `2`) does the same without a restart; `debug.xegfx_pm_test=2` tries it while awake; `debug.xegfx_pm_info` |
| `xeintelfbpipemisc=1` | the pipe rounds and keeps precision as Linux sets it, for banding in gradients on panels of 6 bits (display 12 and 13); `debug.xefb_pipe_misc` |
| `xeintelfbhidpi=1` | experimental: up to five desktops larger than the panel, shrunk to it by the display engine, so macOS can draw at 2x ("looks like 1600x900" on a 1080p panel). Tiger Lake and Alder/Raptor Lake-S, built-in panel only; reserves about 32 MB; the panel goes dark for a second or two when entering or leaving one. Up to 0.3.0 System Settings then lists the panel's own size only once, as the shrunk 2x desktop, and `g15/tela.swift` can pick the plain 1x mode; later versions should list both (the plain one as "low resolution"). `3` keeps the old list |
| `xegfxagdc_fbcapex=0` | colour profile, Night Shift and gamma back on the GPU. By default the display engine applies them on Tiger, Rocket, Alder and Raptor Lake; try this if colours look wrong |
| `-xeintelfbnopipetiming` | no panel timing read from the display hardware when the EDID has none that fits |
| `-xeintelfbnobl` | no brightness control |
| `xeintelfbaux=1` | brightness for a panel that takes its level over the display cable (AUX) instead of a PWM signal, most OLED ones. Only looked for when the firmware left no PWM running; off by default, seen working on two laptops. 3 turns the panel on as 0.3.0 did, 5 keeps bit 7 of DPCD 0x344 out, 9 uses it even where a PWM is running (a panel that stops listening to the PWM after it was turned off; tested only in a simulated laptop); also `debug.xefb_aux`, and `debug.xefb_aux_info` tells how it went |
| `xeintelfbblmin=<0-64>` | lowest brightness, in 1/255 (13 unless the firmware's table gives another) |
| `xeintelfbrestore=<0-63>` | what is given back to the display after a sleep that cut its power (S3), and only where it was lost: 1 panel power delays and backlight period, 2 the port's PHY, 4 the cursor. 8 is for display 12 and for any sleep: the pipe's memory bus credits and line time. 32 is also for any time the panel was off: its own brightness settings, which some panels forget. 47 by default, all five; 15 leaves the last one out. 16 gives nothing back: it lists in the log what else a sleep changed (after S3 that list is always there). Also `debug.xefb_restore` |
| `-xeintelfboff` | the panel stays on Apple's basic framebuffer |
| `xeintelfbpower=<bits>` | screen power settings at boot, as `debug.xefb_power` (see CHANGELOG 0.1.1); 249881 on the G15. Alder/Raptor Lake-P, U, H, N: 98304 turns the panel off during sleep; 229376 also uses DC9, which **works on two laptops so far** (Latitude 7430, `46a8`; ROG Zephyrus M16, `46a6`): try it only where sleep already works, and set it first with `sudo sysctl debug.xefb_power=229376`, which a restart undoes |
| `-xefbsleep` | **allows system sleep**: without it the framebuffer forbids it (`sleep forbidden` in the log). It also logs the sleep path and the IOGraphics handshake; `sysctl debug.xefb_sleep_info`. The laptop itself must be able to sleep: where S3 is missing or broken, the test laptop uses [S0ixStandby](https://github.com/labrouss/S0ixStandby) (Deep Idle; `ioreg -rd1 -c IOPMrootDomain \| grep DeepIdle` must show `Yes`). Keep `-xefbsleep` with it, and leave its `-s0ixgpureset` off. **A real S3 sleep is still being tested** (`Wake from Normal Sleep` in `pmset -g log`; Deep Idle says `Wake from Deep Idle`). It cuts the GPU's power: from 0.3.1 the GPU is started again after it, and from 0.3.2 the picture comes back on the XPS 13 9320 of [#39](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/39), where one wake still failed with 0.3.2-beta.1. Hibernation was not tried |
| `xegfxdual=0\|1` | dual-GPU mode (README): absent = automatic, 0 = off, 1 = on; `debug.xeaccel_dual` |
| `-xegfxnoflip` | copies each composited frame to the panel instead of scanning it out directly (0.1.3); `debug.xeaccel_iop_xe_flip` |
| `xegfxdrain=0` | up to 75 Hz, the screen's queue is left full after a late frame, as up to 0.3.2 (`debug.xeaccel_iop_xe_drain`) |
| `xeintelfbvblrest=0`, `xeintelfbvblclock=0` | macOS is not told again when the vblank is after the panel rested, or gets the length of a frame from the EDID, as up to 0.3.2 |
| `xeintelfbext=0` | a monitor on DisplayPort as the only display: its name is not read, and it is not brought back after it was switched off, as up to 0.3.2 |
| `xegfxflippause=0` | on a fast panel set to a slower rate (120 Hz at 60 or 48), polls for each frame as up to 0.3.1 instead of sleeping until it is shown; `debug.xeaccel_iop_xe_flip_pause` until the next start |
| `xegfxagdc_scaled=0` | macOS copies the whole screen once more per frame in every resolution but the panel's own, as up to 0.3.0; try it if the picture is wrong only there |
| `xegfxrevive=<0-100>` | how many times in ten minutes a GPU that the driver has given up on is started again (3; 0 = never); `debug.xegfx_revive` |
| `-xegfxnoaging` | the GPU's queue as up to 0.3.0: behind heavy programs an ordinary one can wait 2 s (`debug.xegfx_aging`) |
| `-xegfxnovmstretch`, `-xegfxnovmkpages` | memory of new pictures taken page by page, and nothing kept for their lists, as up to 0.3.0 (`debug.xegfx_vm_stretch`, `debug.xegfx_vm_kpages`) |
| `-xegfxnochunk` | GPU object pages one at a time, without the zeroed reserve (0.1.3); `debug.xegfx_vm_chunk`, `debug.xegfx_vm_pool`. The default with more than 48 GB of memory |
| `-xegfxvmguard` | larger store of ready pages, by the memory (64 to 256 MB) |
| `-xegfxnovmguard` | allows the contiguous memory search inside a frame again, as in 0.1.3 to 0.1.5 (can freeze the screen when memory is nearly full) |
| `-xegfxfixedpool` | the store of ready pages stays at its boot size instead of growing with a large desktop |
| `-xegfxvmloose` | the blocks of 16 pages come from anywhere in memory, with no request for contiguous memory; also with more than 48 GB. For a test; `debug.xegfx_vm_loose` |
| `-xegfxvmtrace` | picture memory given back is held for 10 s, and a late write to it goes to the log (`LATE WRITE`). Only for a test, issue 32; `debug.xegfx_vm_trace` |
| `-xegfxchunk` | the blocks of 16 pages also with more than 48 GB of memory, where they are off because of the panics of issue 32. Only for a test |
| `xeintelfbscalerfix=0` | display 13: leaves out three registers that keep the lines in place at a resolution other than the panel's own; only if the picture is skewed there |
| `xegfxbox=1` or `2` | only to find out why a Mac freezes: records what is going on until the last second, see below. `2` also makes a frozen Mac panic after a minute, if its kernel still runs. Leave it out otherwise: it writes to the disk every second |
| `-xegfxvtd` | starts even when VT-d translates the iGPU's own memory addresses, which XeGfx does not support (it stops and says so in the log) |
| `-xegfxoff` | XeGfx never starts, with or without `xegfxboot=1` |
| `xegfxvideo=0` | no Intel video decoders or encoders |
| `-xegfxnovp9` | VP9 is not reported as a hardware decoder |
| `-xegfxairplay` | AirPlay mirroring can use the Intel H.264 encoder, from the second mirroring after a start. Off by default. A Latitude 7430 got 28 to 29 frames per second on its TV with it ([#35](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/35)) |
| `-xegfxwebkitoff` | XeGfxWebKit stays off (only when it is loaded) |
