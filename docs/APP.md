# XeGfx Setup: how to use the app

XeGfx Setup is a Mac app for hackintoshes with an Intel GPU. It tells you what suits your Mac, installs and updates the XeGfx driver, prepares
a test EFI, makes a rescue USB stick, and shows CPU, GPU and memory usage. It needs macOS 13 or later. The language can be English or Portuguese.

**The driver is research code.** It can panic or leave a black screen. Make the [rescue stick](#rescue-usb-stick) before you install or update it.

- [Open it for the first time](#open-it-for-the-first-time)
- [This Mac](#this-mac): model, diagnosis, report
- [Install](#install): driver, signature with AMFI on, rescue stick, test EFI, other kexts, boot arguments
- [Monitor](#monitor), [Menu bar](#menu-bar) and [Mux Switch](#mux-switch-beta)
- [If the Mac does not start](#if-the-mac-does-not-start)
- [What the app changes, and what it never does](#what-the-app-changes-and-what-it-never-does)

## Open it for the first time

1. Download `XeGfx-Setup-<version>.zip` from the [releases](https://github.com/rodgod-rr/XeGfx-intel-drivers/releases), open it, and move **XeGfx Setup** to the Applications folder.
2. Open the app. macOS says that it cannot check the developer, because the app has no paid Apple signature.
3. Go to **System Settings > Privacy & Security** and click **Open Anyway**. This is needed once.

## This Mac

The app checks the Mac when it opens. This only reads; nothing is changed.

| Part | What it shows |
|---|---|
| Model | The Mac model chosen in your EFI (SMBIOS), the real CPU and GPU, macOS and OpenCore |
| What suits this Mac | XeGfx and IntelHybridCores, each marked as below |
| Diagnosis | Each check, and whether it passed |
| Boot arguments in use | The ones this Mac started with, with an explanation of the common ones |

- **Recommended** or **Reported working**: someone ran it on that model.
- **Experimental**: it may work, but nobody confirmed it.
- **Caution**: there is a known problem on that model.
- **Not for this Mac**: the app does not offer it.

**Send report…** shows the whole text first. Then it copies the text and opens the GitHub form; you paste, read and publish it yourself. Serial
numbers, UUIDs, addresses, and user and computer names are taken out. **Show files** opens the folder with `report.txt` and, when no check failed, `machine.json`.

## Install

### Install or update the driver

1. In **XeGfx graphics driver**, click **Check for updates**. The app asks GitHub only when you click.
2. Click the button with the new version. The app offers to make a rescue stick first. Accept it if you have none.
3. Type your password in the macOS window. The app never sees it.
4. Wait for **Installed**, then restart.

The app compares the download with the checksum on GitHub and rehearses the installation before the real one. The first start after an update is slower, because the shaders are compiled again.

- **The driver works only with an EFI prepared for it.** On a first installation, prepare a [test EFI](#test-efi) too. The [README](../README.md#install) has the whole order.
- **AMFI:** the driver has no Apple signature. If this Mac would refuse it, the app does not install it. It needs [this Mac's own key](#run-the-driver-with-amfi-on), AMFIPass, or AMFI turned off.
- **Your own certificate:** if the Mac accepts only your own signature, the app asks for your signing script. The script gets the files as arguments and
  runs as administrator. The app tries it on a throwaway file first and stops if the file is not signed.
- **Remove…** takes the driver out with the driver's own script. An EFI prepared for XeGfx then starts without acceleration on the Intel GPU.

### Run the driver with AMFI on

AMFI is the macOS protection that checks signatures. Many hackintoshes turn it off with `amfi_get_out_of_my_way=1`. The app can sign the driver with a key made on
this Mac instead, and [AMFIAnchor](https://github.com/b00t0x/AMFIAnchor), by b00t0x, makes AMFI accept that key. This is optional. The EFI needs Lilu 1.7.2 or newer.

**Steps 1 and 2 worked on the test laptop, where AMFI accepted the key. Steps 3 and 4 were not done on a real Mac yet, so use a USB stick and keep your working EFI as it is.** The box **Driver signature, with AMFI on** marks each step only after it checked it on this Mac:

1. **Make the key…** and type your password. The key stays in `/Library/Application Support/XeGfx Setup Signing`. Only the administrator can read it, and it never leaves the Mac.
2. In the [test EFI](#test-efi), turn on **Signature with AMFI on**, prepare the stick, and start from it. AMFI is still off at this point.
3. Install the driver again. The app now signs it with the key.
4. Click **Undo everything** on the stick's EFI and prepare it again. **The app now takes `amfi_get_out_of_my_way` out by itself.** Start from the stick.

- The app keeps the argument while AMFI would refuse something, and names it. Another GPU's driver without a certificate is one example.
- If the screen stays black, start without the stick: the internal disk's EFI still has AMFI off.
- After a good test, copy the EFI to the internal disk yourself. The app never does it.
- AMFIAnchor's own documentation says that a restart sometimes froze in its tests, with the cause unknown.
- A Mac that already has its own certificate does not need this. To remove the key, first put `amfi_get_out_of_my_way=1` back and restart, then delete that folder and install the driver again.

### Rescue USB stick

It starts the Mac with a copy of your EFI, and adds two entries to the OpenCore menu that turn the driver off and on.

1. Connect a USB stick in FAT32 format. To format one, use Disk Utility, **MS-DOS (FAT)**. This erases the stick.
2. In **Rescue USB stick**, choose the stick and click **Create rescue stick…**.
3. Type your password. It is used to read the EFI of the internal disk, which is not changed.
4. Wait for the message that it is ready before you remove the stick.

The app does not format the stick. An EFI already on it is kept as `EFI-old-<date>`. **Start the Mac from the stick once, while everything works**, so you know that it can.

### Test EFI

Here you try an EFI with XeGfx or IntelHybridCores from a USB stick, without touching the one that works.

1. Copy your working EFI to a FAT32 stick, and choose the stick in the app. In the working EFI, list `boot-args` under `NVRAM` > `Delete`, or the normal boot inherits the stick's.
2. Choose what to prepare: XeGfx, IntelHybridCores (for CPUs with P and E cores; it takes the place of CpuTopologyRebuild, and an older version of itself on the stick is replaced), the rescue entries, and the NVIDIA driver off for the first test.
3. Read **What will change**. The list follows each choice.
4. Click **Prepare the stick…**, restart, and choose the stick in the computer's boot menu.

The original `config.plist` stays beside the new one, and **Undo everything** puts it back. The app does not copy the EFI to the internal disk. After a good test, you do that yourself.

### Other kexts

Click **Open the folder**, put your kexts there and return to the app. They go to the test EFI with their plugins, each one after the kexts it needs. A
kext with a missing dependency is refused. A kext that is already in the EFI is replaced by yours, and undo puts the old one back.

### Boot arguments

The arguments already in the EFI stay, except those of another Intel graphics driver when you choose XeGfx. **Bring the ones in use here** adds those this Mac started
with. You can turn each one on or off, or type another. They are written to the test EFI, never to the running system.

## Monitor

It shows CPU usage for each core, CPU temperature, each GPU (Intel and NVIDIA side by side), RAM and swap. P and E cores are told apart when
IntelHybridCores is loaded. Intel GPU usage needs XeGfx 0.2.0 or later. An NVIDIA GPU that is powered down appears as **Asleep**. The app reads only while the monitor is visible.

## Menu bar

1. Turn on **Show in the menu bar**.
2. Choose the items: CPU, temperature, GPUs, RAM, swap.
3. Choose the layout. **Condensed** puts everything together in two rows. **Linear** gives each item its own place.
4. For colours, turn on **Coloured names** and click the dot of an item. **Original colours** undoes your choices.

Click an item to see the graphs, and right-click it for the menu. **Open at login, in the bar only** needs the app in the Applications folder.

## Mux Switch (beta)

This tab appears on laptops with an Intel and an NVIDIA GPU. It moves the built-in display to the NVIDIA GPU and back, on laptops that have a display mux.

1. Read **What is missing to turn it on**. It lists the boot arguments, and has an **Install…** button for the two kexts the NVIDIA GPU needs. Restart after both.
2. Click **Turn the mux on** and type your password. The display goes dark for a few seconds.
3. A window on the built-in display asks if everything is right. Click **Stay on NVIDIA** within 30 seconds. Without an answer, the display goes back to the Intel GPU by itself. The window then says so, until you click **OK**.
4. To go back, click **Turn the mux off**. A restart always begins on the Intel GPU.

**Show the NVIDIA GPU in the menu bar** adds an item with core, memory and video usage. While the GPU is powered down it says **GC6**; the official NullMoth 3.4.1 never powers it down, so there you always see the numbers. The layout and the colours work as in the Menu bar tab. Click it to turn the mux on or off from there.

It has been tested on one laptop only. Save your work before the first try, and tell us in an issue how it went.

## If the Mac does not start

1. Turn the computer off and connect the rescue stick.
2. Turn it on, open the boot menu (F12 on many laptops) and choose the stick.
3. In the OpenCore menu, choose **XeGfx: turn off**.
4. Read the message, press a key, and start macOS. The screen works without acceleration, so it is slow.
5. Open XeGfx Setup. In **Install**, remove the driver or install another version. To try the driver again, click **Turn on again…**, or choose **XeGfx: turn on again** in the OpenCore menu.

If the message says **FAILED**, the computer did not accept the change. Nothing was written, so the driver is still on. You can still start from another EFI that works.

"Turn off" is written to the computer's memory (NVRAM), so it also applies when you start from the internal disk. It stays until you turn the driver on again.

## What the app changes, and what it never does

| Action | What changes |
|---|---|
| Open, diagnose, monitor | Nothing, except the app's own files in `~/Library/Application Support/XeGfx Setup` |
| Install, update or remove the driver | The driver's files in `/Library`, through the driver's script |
| Test EFI, rescue stick | Only the USB stick or the folder you chose |
| Turn on again, rescue entries | Two XeGfx values in NVRAM |
| Mux Switch | Which GPU the built-in display uses, until the next start. **Install…** replaces two NullMoth kexts and keeps a copy |
| Make the key | A folder only the administrator can write, `/Library/Application Support/XeGfx Setup Signing` |

It never writes to the internal disk's EFI, never turns off SIP or AMFI, and never uploads anything. The **Credits** tab names the projects inside the app and shows their licences.

**Tested so far, on one Mac (Dell G15 5530):** the diagnosis, the monitor, the menu bar, the preparation and undo of an EFI folder, both rescue entries in the OpenCore
menu, installing and updating the driver (0.2.0, 0.2.1 and 0.2.1-2), and making a rescue stick, whose files were checked, and the signing key: with AMFI on, macOS trusted a program signed with it. **Not confirmed yet:** starting a Mac from a
rescue stick made entirely by the app, installing the driver signed with the app's key, and a first installation on a Mac that never had XeGfx.

Problems: [open an issue](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues) and paste the text of **Send report…**.
