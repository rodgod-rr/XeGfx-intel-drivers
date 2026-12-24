# XeGfx Setup

How to use it: [docs/APP.md](../docs/APP.md). This page is about the source.

A Mac app for hackintoshes with an Intel iGPU. It finds the real CPU and GPU, says which of
[XeGfx](https://github.com/rodgod-rr/XeGfx-intel-drivers) and [IntelHybridCores](https://github.com/rodgod-rr/IntelHybridCores) suit them, and checks the setup.

**0.2.1 is the first public version.** Checking only reads. Preparing a test EFI changes a USB stick or a copy. Installing the driver asks for the
administrator password.

- Install: prepares a test EFI on a USB stick (or a copied folder) for XeGfx and IntelHybridCores, with boot options. It lists every
  change first, keeps the original `config.plist` and can undo. FAT volumes that are not USB, a memory card or a disk image are refused, so
  the internal disk's EFI is never touched. Boot arguments: the EFI's own stay, those in use on
  this Mac can be brought over, and each can be turned on or off. IntelHybridCores 0.5.2 (MIT) is in `vendor/`; an older one on the stick
  is replaced, and comes back with undo.
- Rescue: two entries in the OpenCore menu, "XeGfx: turn off" and "XeGfx: turn on again", for a Mac that no longer starts. The tool (`rescue/`)
  writes only the NVRAM counts the driver's boot guards read, so it also works for an EFI on another disk. The app can turn the driver on again too.
- Rescue USB stick: copies this Mac's EFI to a FAT32 stick and adds those entries. The password is used only to read the internal EFI partition,
  mounted read-only. The stick is not formatted, and an EFI already on it is kept as `EFI-old-<date>`. Before a driver update the app asks about it.
- Other kexts: drop them in the app's Kexts folder and they go to the test EFI too, plugins included, each after the ones it needs. A missing
  dependency is refused, a kext already there is replaced by the other version, and undo puts it back.
- Driver: finds the newest XeGfx release on GitHub, checks its SHA-256, and installs or removes it with the release's own script, after a
  rehearsal. It refuses when AMFI would not accept the driver; a Mac with its own certificate needs its signing script. GitHub is asked only when you click.
- Signature with AMFI on (`Sources/Signer.swift`): makes an RSA chain on the Mac with the system's openssl, writes the codeless anchor kext, puts it in the test EFI with
  AMFIAnchor 0.1.2 (BSD-3-Clause, by b00t0x), and signs the driver with rcodesign 0.29.0 (MPL-2.0). `amfi_get_out_of_my_way` goes only when AMFIAnchor reports the key as
  accepted, the installed driver carries it, and every other driver has a certificate. `--key` shows where it stands.
- Monitor: CPU per core (P and E with IntelHybridCores), temperature, each GPU (Intel and NVIDIA side by side), RAM and swap. It reads only while the
  window is visible. Intel GPU usage needs XeGfx 0.2.0 or later.
- Menu bar: choose what is shown, all together in two rows or each item on its own. Each name can have its own colour. Click for the monitor, right click for the menu. It can open at login.
- English by default; Portuguese can be chosen in the window.
- Files, in `~/Library/Application Support/XeGfx Setup`: `report.txt` (always) and `machine.json` (only when no check failed).
- The app uploads nothing. "Send report" shows the whole text, copies it and opens the GitHub form; you paste, read and publish it.
- Serial numbers, UUIDs, addresses, user and computer names are taken out.

Build with the Command Line Tools: `RCODESIGN=<rcodesign from the apple-codesign 0.29.0 release, macos-universal> bash build.sh`. Licences: `vendor/Licenses`. Without the window: `XeGfxSetup --report` or `--json`.

"Recommended" means someone ran it on that model (`Sources/Diagnosis.swift`). The GPU list comes from the Linux i915 driver (MIT, Intel Corporation).
