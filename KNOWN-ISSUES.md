# Known issues

As of 0.1.5. Seen on the G15 unless the row says otherwise.

| Area | Problem |
|---|---|
| Window animations | Maximizing and restoring windows no longer stutters, but runs at 25-40 frames per second, not 60. The limit is WindowServer's composition on the GPU: about 5 full-screen render passes per command buffer, which is heavy for a 16 EU GPU. Reduce transparency (Accessibility → Display) helps a little. |
| Freezes when memory is nearly full | The screen can stop for seconds (15.7 s once, leaving full screen on a 16 GB laptop with little free memory). The driver's store of ready memory pages (64 MB) runs out, and it then looks for new ones inside WindowServer's frame. A larger store (256 MB) did not prevent it. The next version has a fix, on by default (`debug.xegfx_vm_guard`), not yet proven over a long session; until then, closing apps to free memory should make it less likely (not tested). |
| Display | Up to 0.1.4, a stripe or a wrong picture sometimes showed for one frame after waking from sleep. Not seen on 0.1.5 so far; tell us if you still get it. |
| Smaller resolutions on Alder Lake-H/P | On a ROG Zephyrus M16 (`46a6`, 2560x1600 panel), every size below the panel's own shows the picture shifted to the right and wrapped around, and trembling ([#6](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/6)). Cause not found. Sizes that macOS draws at 2x on the full panel are fine. `-xeintelfbnomodes` hides the smaller sizes (and the extra refresh rates). |
| Sleep | Sleep and wake work (menu, lid, keyboard, trackpad), but the chipset does not reach its lowest sleep state (SLP_S0), so sleep uses more battery than on Windows. |
| Dual GPU | Core ML and Vision still choose the NVIDIA GPU and keep it awake; cause not found. Chromium browsers did too up to 0.1.5, because of the sandbox problem below; with the fix Chrome 159 takes the Intel GPU. Electron apps were not checked again. On the G15 these are listed as denied in NullMoth's `nvmtl-allow.txt`. |
| Chromium browsers | 0.1.5, when the Intel GPU is the only one: Brave and Chrome 159 draw everything on the CPU, because their GPU sandbox refuses a temporary file our Vulkan driver makes ([#3](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/3)). Will be fixed in 0.1.6. `--disable-gpu-sandbox` works around it, but removes a protection against malicious pages: use it for tests only. |
| XeGfxWebKit | The kext in 0.1.4 and 0.1.5 cannot be injected (OpenCore says `Invalid Parameter`): it asks for a symbol that macOS does not have ([#3](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/3)). Fixed for the next version. Until then use the one from 0.1.3; its source is the same. |
| Video calls and other video conversion | The first time an app converts video through VideoToolbox (Discord, for one), it can stop for many seconds with several CPU cores busy, while one large shader is translated ([#3](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/3)). The next version does less of that work. |
| Failed starts | After two starts that end before 2 minutes, `xeintelfb-starts` in NVRAM keeps our display driver off, and nothing clears it by itself; the log then says `AGDC never came up`. Clear it with `sudo nvram -d 7C436110-AB2A-4BBB-A880-FE41995C9F82:xeintelfb-starts` and `sudo nvram -d xegfx-boot-starts`, or run the installer again. |
| Scrolling | Scrolling in browsers and lists can feel less smooth than it should. A higher GPU clock alone does not fix it; the time goes to the CPU side of composition ([#1](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/1)). |
| NVIDIA only (iGPU off for the display) | The panel is then driven by NullMoth, not by XeGfx: System Settings offers only 3 resolutions, only 120 and 60 Hz (XeGfx has 5 sizes and also 90 and 48 Hz), and there is no brightness control. |
| Vision | Text recognition on the GPU is sometimes wrong. Cause not found. |
| First start | Every update compiles the shaders again, so the first start after it can be slow. Also, the first time an app or web page draws something new, its shaders are translated and compiled, so it can take a few seconds and heat the CPU. After that they come from the disk caches. |
| Signing | Release binaries are signed ad hoc. With AMFI fully on, the Metal plugin does not load and the screen may stay black. With `amfi_get_out_of_my_way=1`, macOS 26 was reported to refuse new permission requests (microphone, camera) without asking ([#3](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/3)). |
| Testing | Only four machines are known to show a desktop with this driver: the Dell G15 5530 (`a78b`), an ASUS Vivobook 15 X1504ZA (`46a8`), a Lenovo IdeaPad 5 14ITL05 (`9a49`) and an ASUS ROG Zephyrus M16 GU603ZM (`46a6`). |
| Tiger Lake | 0.1.5 works on an IdeaPad 5 (`9a49`, macOS 15.8.4, [#2](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/2)). Its owner still reports long stalls, a Geekbench 6 Metal run that does not advance, glitches in Steam and a Memoji preview that does not update. |
| Camera RAW | Developing a 60 MP photo takes longer on a 16 EU GPU than on the CPU (about 18 s against 12 s in our test). On the NVIDIA GPU, NullMoth's Metal plugin has the same code that crashed Preview; the fix here covers only the Intel GPU. |
| HiDPI modes | Off by default. Sharper, but heavy for a 16 EU GPU. The first switch to one can take a moment to settle. |
| Full screen | Electron and Chrome windows show the old size, or grey, for a moment when entering or leaving full screen. Chrome does the same with its GPU use off. |

Found something else? [Open an issue](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues) with the output of
`bash tools/report.sh`.
