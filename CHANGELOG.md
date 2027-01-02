# Changelog

Versions are the kext's `CFBundleVersion`. "Booted" means the version ran on the test laptop (Legion 5 15IAX10, Arrow Lake iGPU `8086:7D67`); "built" means it compiled and has not been run. Prereleases with a binary: v0.0.27, v0.0.35, v0.0.36, v0.0.38, v0.0.45, v0.0.46 and v0.0.47.

## rodgod-rr 0.3.3 (not released yet; 0.3.3-beta.1 is a pre-release of it)

Tested so far on one laptop (the G15, display 12) and in the simulated machines, with the data people sent. Not tested yet: a monitor on HDMI or USB-C. Power on the G15, against a build from just before 0.3.2: 1.8 to 1.9 W instead of 1.6 to 1.7 with a still screen, and 5.9 and 8.6 W instead of 6.1 and 8.9 with a small window moving at 60 and 120 Hz. What is new is on by default; each has its switch.

- **A monitor as the only display, on DisplayPort, USB-C or an HDMI port that is DisplayPort inside** ([#42](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/42), a NUC11, `9a49`). Not yet confirmed on that machine as a whole.
  The driver asked the laptop panel's channel (AUX A) for the display's name, and nobody answers there. It now uses the channel of the port the picture leaves by; the owner of that NUC found the same independently and read the name and the refresh rates that way.
  And a monitor that is switched off and on again no longer has to stay black until a restart: the driver looks every two seconds, and when the monitor is back without its link it trains the link again, as Linux does. The log says `monitor:` each time. `xeintelfbext=0` leaves all of this out.
  A USB-C monitor whose cable has to be negotiated again from the start may still stay black: that is not done by this driver.
- **A built-in screen that stays black after it was off** ([#60](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/60), a ThinkBook 14 G6; 0.3.2 did not fix it). Likely causes only, not yet confirmed there. What still differed from Linux is now done as it does: a panel that comes back on another entry of its table of rates gets the old one back;
  rate and lanes go in one message; the second try sets the link up from what the panel says it can do, with training pattern 4 where it has it, says who the source is (Intel's number, which some panels look at) and arms the lanes of the port again.
  A third try, 0.5 s later, gives the panel back what it had been told while the picture was on. None of the later tries runs on a panel that trains at the first, and the log names every value that came back different (`why: panel's own`).
- **A GPU that stayed dead after a sleep that cut its power (S3)** ([#64](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/64), an XPS 13 9320, `a7a0`; [#44](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/44) had the same signs). Not yet confirmed on that laptop.
  When the GPU does not finish its work within five seconds before a sleep, the driver leaves it on. S3 cuts its power all the same, and the way up did nothing, as nobody had taken the GPU down: its interrupts stayed off, so no reset could bring it back until a restart.
  Now new work waits while the Mac sleeps, and on the way up the driver looks whether the GPU still has what it was set up with. If not, it sets it up again and resets it, with the work in place and no app blamed.
  Why the GPU did not finish is now known too, from that laptop's logs. Programs go on closing while the GPU is down, and nobody emptied the list their contexts wait in. After the wake the driver asked the GPU's firmware (GuC) to end contexts it had never heard of; it refused (`action 0x4503`),
  the answer the driver was waiting for never came, and from then on the GPU was never idle. That list is now emptied on the way up. And a program that closed in the moment the GPU went down could hold up the sleep: that wait is gone. The code of 0.3.2 fails in the same way with a make-believe GuC (`tools/tests/test_xg_guc_gone.sh`).
  Tested outside the kernel (`tools/tests/test_xg_pm_down.sh`) and on the G15 while awake: 11 times down and up with programs drawing or being closed, no error in 45,986 submissions; and `sudo sysctl debug.xegfx_pm_test=4`, which does to the GPU what S3 does, was answered with a GPU set up again in 17 ms and no app lost. The G15 does not use S3, so the sleep itself is for that laptop to confirm.
- **A recorder for a Mac that freezes without a panic report** ([#23](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/23)), off unless you set `xegfxbox=1` or `2`. Ten times a second it notes what the driver, the GPU and the processor's sleep states are doing, and a small program writes that to the disk every second.
  With `2` the kernel also panics on purpose when that program has not come for a minute, so a frozen Mac whose kernel still runs leaves a report. It does not prevent a freeze, and it does not assume that the driver is the cause. Tried on the G15 by stopping that program on purpose: after 60 seconds the kernel panicked, and the report had the last samples and the end of the driver's log. That Mac then stayed frozen until the power button was held. How to use it is in `docs/INSTALL.md`.
- **Green or mixed-up video when two videos play in one app** ([#66](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/66), Apple Music's moving covers). Found and fixed by iqsanfm, who sent the patch; thank you. The H.264 and HEVC decoders kept what they read from the stream in memory that all videos of a process shared. Two H.264 videos at once gave wrong pictures in 18 of 60 tries, and now in none.
  And an H.264 video that starts between two key pictures now reports an error, as Apple's decoder does, instead of handing over green pictures. HEVC still does not (see [KNOWN-ISSUES](KNOWN-ISSUES.md)).
- **A shader that only names a function nobody supplies is no longer refused** ([#71](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/71), reported on macOS 27). The call stood on a branch that the app's own constants turn off. macOS 27 itself is still not supported.
- **The brightness that rose with each restart** ([#41](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/41)): the fix in 0.3.2 is confirmed by its reporter.
- **Chrome and Electron apps at 4K** ([#63](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/63)). They waited for the GPU at every piece of a page; now WindowServer waits for the piece, as it does for windows. The pieces are kept in tiles, which the GPU draws in about half the time and reads two to four times as fast when they move.
  Scrolling is what got better. Making a large window fill a 4K screen and back still runs at 42 to 54 frames per second on the G15. Each part has its bit in the second number of `xe-live`.
- **Full screen shows the new page, not the old one stretched**, in Chrome, Electron and Safari: macOS fades between two pictures of the window, and the second was taken before the page had its new size. In our test with Electron, 0 of 24 go wrong now.
- **Clearing and drawing into an app's own surface** ([#70](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/70)). `mtlbench` on the G15 at 2560x1600: clear from 3.4 ms to 0.6 or 0.7, draw from 3.7 to 2.3, blit from 1.8 to 1.7. In real apps the gain is smaller: about 7% less GPU time in one scene of an Electron app. Not measured on other GPUs.
- **Windows and layers that WindowServer reads at another size** are read from tiles where the linear read is slow (4K above all).
- **Compute on display 12 graphics gets only the parameters it uses** (Mesa). Each thread was given up to 20 registers for about 20 useful bytes. Filling memory from a Vulkan app goes from 5 to 15 GB/s on the G15 (Novabench's two transfer tests).
- **Up to 75 Hz, the screen's queue is emptied when it stays full.** One late frame used to leave it full, and everything on the screen came one frame later from then on: 33 ms from drawing to the panel at 60 Hz, now 17. `xegfxdrain=0` leaves it out.
- **Safari no longer waits for the GPU at each piece of a page**; WindowServer waits instead, as it already does for windows. An update of eight pieces takes 15 ms instead of 25 in our test, with 0 wrong of 3,420. Pages scrolled by hand were not measured. `echo "1 2147483648" | sudo tee /Library/GPUBundles/nvmtl-xe/xe-live` turns it off.
- **Chrome and Electron apps keep their compiled shaders** from one start to the next, until the Mac restarts. In a page with 20 new effects, 6 to 9 late frames became 1 or 2.
- **macOS is told the right time of the vblank after the panel rested**, and the real length of a frame. Apps wake at the right moment (0.65 ms after the frame, instead of anywhere from 0.6 to 15.6), but no smoother picture was seen on the G15. `xeintelfbvblrest=0` and `xeintelfbvblclock=0` leave them out.
- **An `xe-live` file from 0.3.1 keeps its meaning.** The installer leaves that file alone, and three of its bits now belong to new choices: who came from 0.3.1 would have had them off.
- **Twelve boot-args are gone**: `-xegfxnoaging`, `-xegfxnovmstretch`, `-xegfxnovmkpages`, `-xegfxnoholdblock`, `-xegfxvmguard`, `-xegfxnovmguard`, `-xegfxfixedpool`, `-xeintelfbnoedid`, `-xeintelfbnovbl`, `xeintelfbvram`, `-nvaccelnoheadless` and `xegfxagdc_bgra`.
  Nobody used them in an issue, and the defaults are the same. Left in the EFI they do nothing. For a comparison, `debug.xegfx_aging`, `debug.xegfx_vm_stretch` and the like still change them while the Mac runs.

## rodgod-rr 0.3.2 (Dell G15 5530, `8086:a78b`, macOS 26.7.5)

- **A panic when a program ends while another one still uses its GPU memory** (`pmap_recycle_page: page ... is referenced`, [#32](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/32)). New since 0.3.2-beta.2.
  A program can hand a buffer's memory to another one, as macOS's own services do with pictures. The driver maps its buffers by physical address, and macOS does not keep such pages for the second program:
  when the first one ended, the driver gave them back while they were still mapped, and macOS panicked. A small buffer went back to the driver's own store instead, so the second program could see somebody else's picture.
  Now the driver ends the program's mapping, asks macOS how many still have the memory, and keeps the pages until the last one lets go (`debug.xegfx_copies` counts them). If a macOS does not answer that question, nothing changes there and the log says so.
  On the G15 with macOS 26.7.5, a program made for this (`g15/medir/copia-viva.m`, 128 MB) panicked 0.3.2-beta.2 at once, also with `-xegfxvmloose`. With the fix, in one run, the second program kept reading the right pages after the first one had ended, and the memory went back when it let go.
  Also tested outside the kernel (`tools/tests/test_xg_copies.sh`). Whether the other panics of that issue have the same cause is not known.
- **A buffer over an app's own memory no longer takes the GPU from the whole process when that memory goes away first** ([#35](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/35); [#54](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/54) ends with the same message, not known yet if it is the same). New since 0.3.2-beta.2.
  Same end as #21, another way in: the app unmaps the memory while the buffer object still exists, and no command uses it. Mesa names every memory of the process in each submission, so the next one failed with `errno 14`, the GPU was lost, and CoreAnimation aborts WindowServer.
  Now the driver puts empty pages of its own in that buffer and the submission goes on (`debug.xegfx_userptr_gone` counts them, and the log says so). Any other failure to take the pages stays an error.
  Reproduced on the G15 in a program of ours (`g15/medir/pagina-solta.m`): one page was enough to lose the GPU. With the fix, on macOS 26.7.5, none of about 1,600 such buffers of 4 KB to 8 MB did, and the driver's memory did not grow. Also tested outside the kernel (`tools/tests/test_xg_gone.sh`).
  With the fix in, WindowServer itself met this case once on the G15, 1.6 s into a screen recording: the buffer got empty pages and the session went on. The kernel log of the crash in #35 has the same line, for the same size of buffer.
- **A GPU hang that passed no longer makes the next start come up without acceleration.** New since 0.3.2-beta.2. The guard that confirms a start after three minutes of desktop never did so once
  the driver's log had a hang in it, even one the GPU came back from in 50 ms, and an unconfirmed start keeps XeGfx off in the next one. A damaged video is enough: H.264 frames under another encoder's header hung the video engine.
  Now a hang starts the three minutes again, and the GPU must draw 60 frames after it. A GPU that is gone draws none, and the start stays unconfirmed, as before.
  Tested with the whole guard in pretended time (`tools/tests/test_gc6_guard.sh`) and with the log of the G15's own case, not yet with a new hang on a running Mac.
- **Display 13 (12th generation laptops and later): a picture that tears and slides when the cursor moves, on a fast screen** ([#50](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/50)). New since 0.3.2-beta.2.
  Found by comparing that laptop's report with i915, not yet confirmed on it. Two differences, both fixed. The hardware cursor kept data for six lines while the memory changes speed, enough at 60 Hz and too short at 144 Hz (35 us, where the firmware gives the picture 47);
  now it is worked out from the panel's timing and the memory's latency, and is never less than the firmware's for the picture. And the display was left to recover by itself when it runs out of data, which i915 always turns off on these displays;
  we did so only in a scaled size, which fits 1600x900 being good and 1920x1080 torn there (`debug.xefb_scaler_fix=0` leaves it as before).
  Both are checked in the simulated laptops, with that one added (`tools/tests/test_xifb_sim.sh`): the old code fails on it, and on two of the others. Nothing changes on display 12, the G15's.
- **Brightness stuck at the maximum after the panel was turned off** ([#43](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/43), an X1 Yoga Gen 6, `9a49`, with `xeintelfbpower=98304`). New since 0.3.2-beta.2. The likely cause, not yet confirmed on that laptop:
  a panel can take its brightness from the PWM signal or over the display cable, and forgets which one when it loses its power. The driver now reads those settings before it first turns the panel off, and gives back what changed, before the backlight goes on.
  The log says what the firmware had left and what was forgotten; `xeintelfbrestore=15` leaves it as before. If that is not enough there, `xeintelfbaux=9` drives the brightness over the cable even though the firmware left a PWM running.
  Checked in the simulated laptops, with a panel that forgets: without this it shines at 100 % where 63 % was asked for.
- **A built-in screen that stays black after it was off: the link is trained as Linux does, and gets a second try** ([#46](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/46)). New since 0.3.2-beta.2, a likely fix, not yet confirmed on that laptop.
  The driver told the panel the training pattern and the lanes' levels one byte at a time, and did not repeat the levels in the second phase. Linux sends both in one message, in each phase. Two laptops with the same symptom
  (clock and equalisation good, no symbol lock) came back with that change under WhateverXe ([396](https://github.com/b00t0x/WhateverXe/issues/396), [253](https://github.com/b00t0x/WhateverXe/issues/253)). A simulated panel that asks for it gives 0.3.2-beta.2 the same line as the log of #46.
  And a link that still fails is trained once more, after half a second without power, as Linux also tries twice. The log says when the second try was needed. If that fails too, it names the panel's status and every register of the port, its PLL and its PHY
  that differs from when the picture was on: `log show --last 10m --predicate 'sender == "XeGfxIntelFB"' | grep why`.
- **The brightness no longer goes up by itself with every restart while Night Shift is on** ([#41](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/41)). New since 0.3.2-beta.2, not yet confirmed on that laptop.
  With Night Shift on, macOS sends the panel more light than the slider asks for (1.54 times on the G15), keeps that raised level in NVRAM (`backlight-level`), and takes it for the slider's own at the next start, where it raises it again.
  Seen on the G15: one restart took the level the slider asks for from 6141 to 9457, with no brightness key pressed. The numbers in #41 follow the same rule, with 1.20 times.
  Now, when the Mac turns off or restarts, the driver puts the level the slider asks for in that entry if the one kept there is higher. It writes nothing otherwise, and nothing while the panel is on the NVIDIA GPU.
  With it, one restart of the G15 with Night Shift on left the slider's level at 5173, where the one kept before had been 7971. Also checked in the simulated laptops.
- **Three more kinds of panel come back after they were off**, found in WhateverXe's issues and in Linux's rules and tried on simulated laptops only; nobody has reported them here. New since 0.3.2-beta.2.
  One behind a mux chip that forgets the link rates without power: they are read again first. One that needs up to a second before it answers. And one that the firmware sends a compressed picture (DSC): the driver cannot set that up again, so it leaves such a panel on, and the log says so.
- **Copying a picture to the screen and converting video colours take less of the GPU.** New since 0.3.2-beta.2. Measured on the G15's UHD, in programs of ours (`g15/medir/copia-pixel.m`, and WindowServer's own video shader outside WindowServer), and in daily use there since. No gain is claimed for the whole desktop: with a small window moving at 60 Hz the laptop takes the same power as with 0.3.2-beta.2 (6.05 and 6.15 W, no clear difference).
  - macOS reads the picture it copies by pixel position. The driver did that with four reads and a blend, about four times the cost of one read; a drawing now uses the GPU's own filter: about 1.1 ns a pixel became 0.4 to 0.55.
    A copy at the picture's own size is the picture bit for bit, now in half float too, where the old way was up to an eighth of a step of 255 away. A moved or scaled copy may differ by one step. Compute shaders keep the exact blend, because macOS's text recognition reads worse without it.
    `NVMTL_PIXEL_EXACT=1` brings the old way back.
  - Mesa left a copy in the shader for each 16-bit number that is the same for every pixel. Without those copies the video colour shader has 149 instructions instead of 200, and 0.68 ns a pixel became 0.56. The picture is the same in the 27 combinations tried, and so are
    26 million results checked against the CPU (`g15/medir/meia-uniforme.m`). `XEGFX_FULL_SCALAR_HF=0` turns it off.
  The first login after the update is slower once, while the shaders are built again.
- **Display 13: the black screen after a real S3 sleep, where the firmware runs the panel from the CMTG** ([#39](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/39)). The firmware of an XPS 13 9320 (`a7a0`) has transcoder A
  follow a separate timing generator, the CMTG. S3 stops it, and the driver wrote the "follow it" bit back: the link trained, but no frame was ever sent. The readings of issue 39 show the generator on before the sleep and off after it.
  When the panel comes back and the generator is off, the transcoder now runs on its own timing. Nothing changes while the generator runs, or on a laptop whose firmware does not use it.
  **Confirmed on that laptop by its owner** with 0.3.2-beta.1: the picture came back with the default settings, after a sleep of 20 s and one of 12 minutes. The hang that 0.3.1 had there after an S3 sleep did not come back in those tests; its cause is still not known.
- **Less CPU when an app converts video for the first time, Discord for one** ([#23](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/23)). VideoToolbox's conversion shader is large, and its bindings were read
  once per thread and per copy: eight threads together did the same work eight times, and a shader the translator refuses was read again, about 0.8 s of CPU, on every copy. Now it is read once in each process, and a refusal is kept.
  The reading itself also skips a question whose answer nothing used. On the G15, first conversion with an empty cache and 4 at a time (`g15/medir/transfere.m`): 14 to 16 s became 9 to 9.5 s, and the CPU time 22 to 26 s became 11 to 12 s.
  In 1196 shaders of this Mac's cache the translation is the same, byte for byte. Not measured in Discord itself yet.
  **The first login after the update is slow, once:** the shader cache is made again. On the G15 the screen stayed black for about half a minute between the login window and the desktop, and the wallpaper came later; at the next start it was under 5 s. Let it finish, do not power the laptop off.
- **A slow refresh rate on a fast panel: the driver sleeps until the frame is shown, instead of waking the CPU every millisecond. On by default** (`xegfxflippause=0` turns it off, or `sudo sysctl debug.xeaccel_iop_xe_flip_pause=0` until the next start).
  A 120 Hz panel set to 90, 60 or 48 Hz draws at full speed and then pauses, more than half of the time at 60 Hz. Nearly every frame was handed over inside that pause, where the driver spun for 2 ms and then woke every millisecond, up to 15 times a frame at 60 Hz.
  When the panel's line counter stands still (self refresh) it does not sleep and waits as before. Tested on a simulated display at 120, 90, 60 and 48 Hz, and with the counter stopped.
  Measured on the G15 (plugged in, a small window animating, 9 alternating pairs of 8 s per rate): 60 Hz 8.4 -> 5.7 W, 48 Hz 7.9 -> 5.0 W, less in 9 of 9 pairs at both; no clear difference at 90 and 120 Hz. No frame was lost, and frames were not later. Measured again at 60 Hz with `g15/medir/medir.py` (5 minutes a side, a reading every 5 s, two runs): 9.6 -> 7.1 W with a mouse receiver and a watch charger on the USB ports, 9.2 -> 6.2 W without them.
- **Unity games, and any app with a memory allocator of its own, no longer abort when they read their first shader.** A fault of 0.3.1: when its copy of LLVM was cut off from Apple's (see 0.3.1 below), C++'s `operator new` and `delete` were tied to the
  system's too. Where the app brings its own pair, macOS makes the C++ library use it, so LLVM freed memory with the wrong one and the app aborted inside `libLLVM.dylib`. These two are shared again, as in any other library; the rest stays apart.
  It showed only when a shader was not in the cache yet, so a game that had run before could start failing after an update. Found with Hollow Knight on the G15 with the screen on the Intel GPU, which opens again with the fix; also reproduced outside the game (`tools/tests/test_llvm_alone.sh`).
- **A WebGL2 page can no longer take the browser's GPU process down.** A fragment shader with 16 or more inputs that also reads `gl_PointCoord` or the primitive's number crashed the app when its pipeline was made, and after one that reads
  `gl_PointCoord` the first input of the points drawn next was wrong. Two fixes from Mesa's own 26.3 branch (`0672281a5`, `711d016b5`). On the G15, outside a browser: 8 of 19 cases crashed and 3 had wrong colours before, all 19 are right now, and so is a WebGL2 page that crashed WebKit's GPU process before, in WebKit and in Chrome;
  19 image tests give the same pictures, and the CPU work per frame is the same.
- **Low-latency video encoding on the Intel GPU, for Discord's screen share. Off by default** (`echo "1 1073741824" | sudo tee /Library/GPUBundles/nvmtl-xe/xe-live`; an app sees it when it starts again). An app that asks VideoToolbox for low-latency rate control got error -12902 and no encoder: macOS looks for Apple's own video hardware by name before it asks any other.
  Discord asks for it when a share starts, and on the G15 with 0.3.1 its log showed that error and no frame encoded. With the switch, when macOS refuses and only then, the session is made again on our H.264 or HEVC encoder;
  a size that ours does not take keeps macOS's answer. Tested outside Discord with the settings Discord uses, in 1280x720: 30 of 30 pictures, decoded and compared with the source.
  In Discord on the G15 the encoder now opens, where the same share gave the error before. Nobody was watching, and Discord encodes only for a viewer: what a viewer sees is not checked yet.
- **Picture memory from anywhere in RAM, still 16 pages at a time. Off by default, for a test** (`-xegfxvmloose`, or `sudo sysctl debug.xegfx_vm_loose=1` until the next start;
  [#32](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/32)). The blocks of 16 pages were asked for as one physically contiguous piece. For that macOS searches its memory and may move other pages out of the way,
  and only with those requests did a laptop with 64 GB panic. The new blocks need no neighbouring pages, so macOS takes them from its list of free pages, as it does for a single page. With more than 48 GB of memory,
  where the blocks are off, `-xegfxvmloose` turns them on in this form only. The GPU cannot use 64 KB pages for such a picture. On the G15 (16 GB, 3 alternating pairs, no GPU failure): four new 3840x2160 pictures take 29.1 ms instead of 36.0, one alone takes the same 5.7 ms,
  and a new 1920x1080 one 2.1 ms instead of 1.9. The GPU reads such a picture up to 1 % slower. It does not avoid the panic of that issue whose cause is known now (the first entry above).
- **A sleep no longer ends in a panic when the GPU cannot go idle** ([#44](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/44)). Before a sleep the driver waited, with no limit, for the GPU's engines to park. A reference that never goes away held that wait until macOS panicked after 180 seconds.
  Now it waits 5 seconds and leaves the GPU up (`the GPU stays up` in the log); the Mac sleeps with it on. Reproduced and tested outside the kernel (`tools/tests/test_xg_pm_down.sh`), not on the laptop of that issue.
- **A GPU that the driver had given up on is started again** ([#39](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/39), [#44](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/44)). When a full reset fails, i915 refuses all work from then on. WindowServer dies of it, the next one finds no Metal device, and the screen stayed black until a restart.
  Now the first program that is refused makes the driver try again: at once, after 5 and after 20 seconds, at most three times in ten minutes. A sleep brings such a GPU back too, as in Linux.
  `xegfxrevive=0` turns it off, and so does `sudo sysctl debug.xegfx_revive=0` until the next start. Tested outside the kernel. Whether it is what happened in those two issues is not known.
- **Three faults of the panel's way back from a sleep, found by running the kext on simulated laptops** (`tools/tests/test_xifb_sim.sh`; the first two need `xeintelfbpower`). New since 0.3.2-beta.2. The G15, a display 12, slept and woke twice with them, its panel back in 0.26 s; the other laptops have not tried them yet.
  A real S3 sleep makes the GPU forget which PLL feeds the panel. The driver opened the clock without choosing again, so a panel on the second PLL (a Latitude 7430, for one) would have stayed dark; the firmware's choice is now written back, as Linux does.
  After a sleep with the display core off (DC9) the mouse pointer was missing until it moved; it is now back with the picture. On display 12 without the power-well option, DC9 turned all power wells off and on at once; now one by one, in Linux's order.
- **The whole framebuffer kext is tested on simulated laptops before a release.** Its source runs as an ordinary program on a model of the display engine and the panel, with the register values five laptops sent (`a78b`, `a7a0`, `46a8`, `46a6`, `a7a1`): every mode, brightness, and each kind of sleep,
  with a check after every step that a picture is on the panel. 0.3.1 fails there with the faults of issues 39, 41 and 46.
- **The panel is always told which line coding is used when it is turned on again** ([#46](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/46)). The driver wrote back what the panel had answered before, which can be 0; Linux always writes 1. A guess at why a ThinkBook's panel stays black, to be confirmed there. The log's `panel: off` line shows more of the panel's settings.
- **The saved brightness is no longer 0 when macOS asks for it with the screen dark** ([#41](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/41)), which could bring the screen back at its lowest level.
- **An empty `xe-live` file means the default switches** ([#45](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/45)). It turned all of them off, as `0` does, and with them colour compression and the shortcuts of the compositor: more GPU work for each frame. `0` still turns all of them off.
- **With `-xegfxairplay`, VideoToolbox's own encoding service gets our encoder too** ([#35](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/35)). That service lives on from one session to the next, but the driver took it for a command-line tool and stayed out.
- **An argument with a dash too many or too few is named**, in the report and in XeGfx Setup's Boot-args tab ([#42](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/42)): nobody reads `-xegfxboot=1`, the right one is `xegfxboot=1`. The tab also has `-xegfxvmloose`, `-xegfxairplay` and `xegfxflippause=0`.
- **A test for the panics with 64 GB** ([#32](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/32)): with `-xegfxvmtrace`, picture memory that goes back to macOS is first held for 10 seconds with a pattern in it, up to 512 MB. A write that comes late goes to the log (`LATE WRITE`) with its address, and that memory is not given back.
  A panic without such a line means that somebody else damaged the memory. It costs memory and some CPU: only for a test. `sudo sysctl debug.xegfx_vm_trace=2` makes a late write on purpose, to see that it is found.
- **Apps that keep the address of their environment no longer crash** ([#47](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/47), Ghostty 1.4.0 from the Dock). The plugin and the video library set a few variables in the app they are loaded into, and libc moves or shortens the app's own list when that happens. Now they make a new list and leave the app's as it was. Thanks to @DaguDuiyuan, who found the cause.
  With an NVIDIA GPU next to the Intel one, NullMoth 3.4.1 changes the list too, so such an app can still crash there.
- **What the G15 has used for days is now on for everybody, with no switch of its own**:
  - The built-in panel's picture is drawn in tiles, where the display engine can show them (display 12: Tiger, Rocket and Alder/Raptor Lake-S and HX; on display 13 nothing changes). On the G15, since December 23: 25 % less GPU time to go into full screen, 12 % less to leave it.
  - The windows of apps are drawn in tiles first where that pays, and copies into a window are made by a compute kernel: 0.4 ms instead of 1.45 for a 1920x1080 picture.
  - WindowServer draws without CoreAnimation's generic shaders and asks the GPU's firmware for its low latency mode. Apps keep smaller tables, and barriers leave out what a draw does not need.
- **`xe-live` is simpler.** A `0` turns off everything that makes the desktop cheaper, for a screen that looks wrong. No file, an empty one or any other first number leaves all of it on: a file from 0.3.1 still works, but its bits no longer choose one by one.
  Three choices are left in the second number, off by default: `268435456` and `536870912` (two waits for the GPU, see 0.3.1) and `1073741824` (the low-latency encoder above). About thirty bits for tests are gone, and so are `-xegfxvmdry` and `-xegfxvmkeep`, which brought nothing when measured.
- **The guides were gone through for what no longer holds**: S3 sleep, AirPlay, the machines and macOS versions that work, and boot arguments that were missing. The install guide in Simplified Chinese now matches this version.
- **XeGfx Setup puts AMFIAnchor and this Mac's key before AMFIPass in the EFI** ([#49](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/49)). It added them at the end of the list. After AMFIPass, AMFIAnchor does not install itself, so AMFI refuses a driver that is correctly signed, and the screen stays black.
  In the log of issue 49 macOS rejects the signed plugin, and AMFIPass is loaded first; the new order is not confirmed on that laptop yet. An EFI that already has both in the wrong order is put right, and the diagnosis says when AMFIAnchor did not install itself. In the app since 0.3.1-2 and 0.3.2-beta.2-2.
- **XeGfx Setup no longer installs the driver when AMFIPass is all there is** ([#43](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/43)). It took AMFIPass as enough, and the guide said so, but in every report with AMFIPass only the driver never came up; the laptop
  of issue 43 works with AMFI off ([#48](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/48)). It now refuses and names the two ways: this Mac's own key, or AMFI off. A Mac where the driver already composes the screen is not refused.
  The diagnosis also checks the signature of the installed driver, and **Send report…** tells how far the last failed start got. In the app since 0.3.1-2 and 0.3.2-beta.2-2.
- **XeGfx Setup: Simplified Chinese is complete**, by [ARMINCHEN789](https://github.com/ARMINCHEN789) ([#17](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/17)): the 282 texts that 0.3.1 still showed in English, mostly the Boot-args and GC6 ones.

## rodgod-rr 0.3.1 (Dell G15 5530, `8086:a78b`, macOS 26.7.3)

- **An app no longer waits for the GPU at each update of its window, by default** (it needed 32768 and 262144 in the second number of `xe-live`). WindowServer waits instead, only for the windows it is about to read and only
  when they are not ready. In daily use on the G15 since December 24, 262144 since December 25. There, at 120 Hz, a window full of text: growing 51 -> 58 frames per second, a steady resize 79 -> 87. `echo 0 | sudo tee /Library/GPUBundles/nvmtl-xe/xe-live` turns it off
  together with the other switches. Who already has a file with numbers in it keeps those numbers: add 65306624 to the second one of a file that has only 0 or 1 there (this and the five CPU switches below).
- **The GPU's clock goes up while the desktop's frames are late, by default** (it needed `xegfxboost=1`; `xegfxboost=0` turns it off, and so does `sudo sysctl debug.xeaccel_boost=0` until the next start).
  In daily use on the G15 since December 24. A load that stays late for more than 10 s, such as a video on a 3840x2160 desktop, gets no higher clock until it ends: there every frame was late, and the step cost 0.4 to 1 W on battery and gave nothing.
  In 1920x1080 on AC power a video took at most 0.1 W more. `xegfxboost=<ms>` or `debug.xeaccel_boost_max_ms` sets another limit. Not measured on a machine with a larger GPU.
- **GC6 for a laptop's NVIDIA GPU: it sleeps while no app uses it, and powers off where the laptop allows it. Beta, off by default** (`nvrmgc6=1`), tested on one laptop only.
  It needs the two NullMoth kexts in the zip, changed by us, and no kext written for one laptop. Where the power cannot be cut the GPU stays in GC6, still powered, and the driver says why.
  A start guard counts each start with it: if the Mac hangs before the start is confirmed, the next one comes up without GC6, until you allow it again. A hang during the sleep of the Mac is not covered.
  To go back, take the boot argument out. See [the guide](docs/INSTALL.md#gc6-for-the-nvidia-gpu-beta).
- **XeGfx Setup: NVIDIA GC6 in the Mux Switch tab.** It shows the state, the counters, what is missing and why the power is not cut, and turns GC6 on and off in the EFI of a USB stick or a copy,
  with the earlier `config.plist` kept beside it. The rescue stick is made with GC6 off.
- **XeGfx Setup: a Boot-args tab.** The arguments of XeGfx, IntelHybridCores and the NVIDIA kexts in this package, by use (sleep, performance, display 12, display 13, beta, diagnosis and others), each with what it does.
  What does not suit the Mac cannot be turned on. They are applied to the EFI of a USB stick or a copy, with a preview and an undo.
- **XeGfx Setup in Simplified Chinese**, and [the install guide](docs/INSTALL.zh-CN.md) too: translated and offered by ARMINCHEN789 ([#17](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/17)). The language is chosen in the window.
  A text without a translation shows in English, and `python3 -I app/tools/texts.py` lists them; the report stays in English.
- **XeGfx Setup: the menu bar comes back after a restart.** The choice was kept, but nothing opened the app at login unless a separate option was found and turned on.
  Turning the bar on now does it; it can be turned off in both tabs.
- **XeGfx Setup: IntelHybridCores is offered on macOS 26 only.** The build in the app does not start on macOS 15, where it was offered too ([#13](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/13)).
  The app now says so, and leaves a build of your own on the stick alone. The list of GPUs and CPUs with reports is up to date.
- **Installing the two NullMoth kexts over those of an earlier XeGfx keeps the copy of NullMoth's own**, so that putting them back does not bring our earlier ones.
- **`report.sh` and the app's report have a part about GC6:** state, counters, the reason of a refusal, the boot arguments that touch it and the start guard.
- **`report.sh` says what the start guard counted**, and the guard's log says so when NVRAM did not take the confirmation of a start.
- **`report.sh`: the name of the Mac and of its user go out as whole words only.** On a Mac called "Mac" the report lost the model ("<host>BookPro16,1").
- **XeGfx Setup: `amfi_get_out_of_my_way` stays while a driver signed with another key is installed.** Any certificate was taken as good; now it must be this Mac's key or Apple's. Found by review, nobody reported it.
- **Less CPU per frame, three switches, on by default** (second number of `xe-live`). With CoreAnimation drawing a desktop-like scene on the G15 (`g15/medir/compor.m`), the three together take 7.7 % fewer instructions and about 12 % fewer cycles a frame;
  a small command buffer takes 41 % fewer instructions (`g15/medir/envio-desenhos.m`). In WindowServer itself, with a window's text growing and shrinking at 120 Hz and no other app drawing: 7 % fewer cycles, 6 % fewer instructions and 5.21 to 4.98 ms of CPU a displayed frame (three runs each way in one boot, `g15/medir/ab-cpu-quadro.sh`); frame rates about the same. The images are the same.
  `2097152`: descriptor sets are taken two at a time, not 32: Mesa clears each one, and a small command buffer uses one or two. `4194304`: the clock that says when to read `xe-live` again is read once per command buffer, not at every bind and draw.
  `8388608`: a finished command buffer is freed without the lock that a submission holds (`g15/medir/fila-solta.m`: 0.5 us instead of 2.4, 16 us at worst instead of 464).
  A fourth, `16777216`, is on by default too: the samplers written in a shader are bound once, not again at every draw while the same function draws and no texture or sampler has changed. On the bench: 3.3 % fewer instructions a frame in a composited desktop scene, 13 % fewer a draw in `g15/medir/samplers-fixos.m`, which draws at random with the shader's and the app's samplers in the same slots; the pictures are the same. In WindowServer (UHD 16 EU, 1080p at 120 Hz, a text window growing and shrinking, no other app drawing, 12 neighbouring pairs in one boot, on top of the three above): 2.7 % fewer instructions a frame, in all 12 pairs, and 1.6 % fewer cycles, in 10 of 12; the milliseconds do not change beyond the noise. No frame was lost.
- **A command list starts at 128 KB, the size Apple's driver uses, not 8 KB.** On by default: `33554432` in the second number of `xe-live`.
  Mesa kept only the first piece of a list from one frame to the next; what did not fit was allocated, mapped and freed again at every frame, 3.6 times in the desktop-like scene. In that scene, with the four switches above on:
  3.4 % fewer instructions, 6 % fewer cycles and 6 % less CPU time a frame (five runs with it and four without, the ranges do not touch), 4 MB less memory in the process, and the same GPU time. A small command buffer costs the same.
  The price is up to 120 KB for each list that would have fitted in 8. The pictures are the same in 18 test programs, in lists of 20,000 draws, and with the switch moved thousands of times while drawing.
- **With more than 48 GB of memory, pages are taken one at a time by default** ([#32](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/32)). A laptop with 64 GB panicked in unrelated parts of macOS, and was stable with `-xegfxnochunk`, or with `maxmem=49152`.
  The cause is not known: this avoids it, on the evidence of one machine. New pictures take longer to get their memory there, about 12 us a page instead of 0.6 (measured on the G15). `-xegfxchunk` brings the blocks back. Nothing changes with 48 GB or less.
- **The kernel's mapping of a page that belongs to a program is removed when the page goes back to it.** It used to stay for good. One panic of issue 32 (`pmap_recycle_page: page is referenced`) says that memory the driver gave back still had a mapping.
  Whether it was this one is not known: only a few rare paths of the driver make such mappings. `sysctl debug.xegfx_pages` now counts them (`kept_maps`, `made`, `back`, `over`, `other`). Tested outside the kernel (`tools/tests/test_xg_kept.sh`).
- **X tiles on the panel are refused outside display 12** (bit 8 of the second number of `xe-live`, off by default). From display 13 on the hardware reads such a picture through page tables that the driver does not build, so it would take pixels for addresses. Found by review; nobody reported it.
- **Two waits for the GPU that nobody needs, two switches, off by default** (second number of `xe-live`, read again while running; not measured in daily use yet). The pictures are the same with and without them.
  `268435456`, WindowServer: on a GPU that is not Apple's, CoreAnimation stops in the middle of a frame at every 128 changes of target and waits for the GPU. With it, the driver answers at once and the frame goes on.
  In a bench frame with 70 translucent groups the CPU side takes 3.5 ms instead of 7.5, with 130 groups 6.4 instead of 14.2 (`g15/medir/espera-128.m`). How often WindowServer gets there is not known yet: in our profiles of the G15 a frame of a window leaving full screen has about 126 passes, near the limit, and the desktop at rest far fewer.
  The idea comes from [CASyncFix](https://github.com/trungkiengrxer/CASyncFix) by trungkiengrxer, which changes CoreAnimation in memory; this is our own code, in the driver, and changes nothing of Apple's.
  `536870912`, the other processes: an app waited for the GPU at every command buffer that draws, also when it touches no window at all. With it, only those that read or write a surface wait.
  On the bench 1.3 ms instead of 3.9 a frame with 24 groups, 3.1 instead of 8.6 with 60. A picture drawn that way and copied to a window, on the same queue or another one: no wrong frame in 200 for the other process or the CPU (`g15/medir/dois-processos.m`, `MEIO=1|2`).
  In WindowServer (UHD 16 EU, 1080p at 120 Hz, a text window growing and shrinking, no other app drawing, 12 neighbouring pairs in one boot, on top of the four switches above) the gain is smaller than on the bench: 2.3 % fewer cycles and 1.6 % fewer instructions a frame, each in 10 of 12 pairs; the milliseconds do not change beyond the noise. No frame was lost.
- **Building from source gives the same Mesa as the release again.** `g15/compilar/fontes.sh` left out the queue priorities, the points where the GPU may switch to another process, and the lighter barriers; the driver runs without them but loses what they do, and two of the patches after them did not apply.
- **A resource a command buffer already holds is no longer checked again at every bind**, and release builds no longer read the clock for a diagnosis they do not have. 1.5 % fewer instructions a frame in the same scene, with no switch.
- **WindowServer no longer loses the GPU when a surface goes away while the GPU is busy** ([#21](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/21): the desktop restarted when System Settings was opened).
  A texture over an IOSurface uses the surface's own pages. When it was freed with a submission in flight, the driver kept its import of those pages until the GPU was done, but let go of the surface at once.
  Mesa names every memory of the process in each submission, so the next one asked the kernel for pages that were no longer mapped: `errno 14`, `VK_ERROR_DEVICE_LOST`, and CoreAnimation aborts WindowServer.
  The surface is now released after the import, and an import that waits to be freed is left out of later submissions. 0.3.0 keeps the last 24 surfaces for 1.5 seconds, which hides this most of the time.
  Reproduced on the G15 in a test program of ours (`g15/medir/solta-superficie.m`), not in WindowServer: with 30 surfaces freed per round 0.3.0's plugin failed 6 rounds of 6, and the new one none of 6; the kernel's messages are those of the report. Not confirmed on that laptop yet.
- **An app that holds a lock while it sends work to the GPU no longer freezes** ([#33](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/33), Roblox: a grey window). In apps, `commit` waits for the GPU when it draws a picture, and it also waited
  for the app's own scheduled and completed handlers; a handler that needed the same lock never ended. Now `commit` waits for the GPU only, as in Apple's drivers; `waitUntilScheduled` and `waitUntilCompleted` still wait for the handlers, as Apple documents.
  Found and explained by artem3333kot. Reproduced on the G15 with a test of ours (`g15/medir/avisos-trava.m`), which the new plugin passes; not tested with Roblox. In 0.3.0, 64 added to the first number in `xe-live` avoids it; keep 32768 in the second one then, or frames can show half drawn.
- **Matrix products of MPSGraph are no longer all zeros on the Intel GPU.** `matrixMultiplicationWithPrimaryTensor:secondaryTensor:`, and `MPSNDArrayMatrixMultiplication` under it, gave no error and a result of zeros. On macOS 26
  that kernel does not make its inner `MPSMatrixMultiplication` for a GPU whose name has "Intel", and then hands it the product. The driver makes the missing part, only in processes that use it, and does nothing if Apple's class changes or makes it itself.
  Eight products on the G15 (`g15/medir/mpsgraph-matriz.m`: square, not square, transposed, half floats, three at once, a copied kernel): all wrong before, all right now against the CPU. No real AI app was tried. `67108864` in the second number of `xe-live` turns it off.
- **A small matrix product (4x4, 1x4, 4x8 and the like) no longer holds the app.** For these MPS takes a kernel of 15 MB with one copy of its body for each pair of number types, and the translator joined all of them,
  copying the whole text once per call: it had not ended after 50 seconds with one core busy. A module over 4 MB that did not translate as written is now cut to the copy its constants select. Eight small shapes on the G15 are right against the CPU, in float and half.
  The first time on a Mac still takes from 10 seconds to a minute, then about one second. Another old fault went with it: two values that only named each other were both removed. 17,290 shaders from this Mac's caches translate to the same bytes as before.
  The translator changed, so apps translate their shaders again the first time each one is opened after the update.
- **The LLVM in the package no longer mixes with Apple's.** The plugin reads shaders with its own copy of LLVM, whose C++ templates were visible to the whole process.
  In an app that had already opened Apple's LLVM (its shader compiler, or OpenGL), about 490 pointers of ours ended in Apple's, which is another version.
  Reproduced on the G15 (`tools/tests/test_llvm_alone.sh` and a program with 36 pipelines): with Apple's compiler opened first the app crashed in LLVM's analysis manager, with OpenGL's it never finished; now both make the same 241 files as without them.
  It may explain the crash seen once in Photoshop 2027; not tried there.
- **A barrier on the pass's own target works in every form.** `memoryBarrierWithResources:` naming the target was treated as an ordinary barrier, so the draws after it read the picture from before the pass (16 of 144 cases in `g15/medir/icones.m`, now none).
  The two other forms were already right. In an app this shows as an old picture inside the new one.
- **Smaller sizes of an icon in half-float or 10-bit colour are no longer empty.** A texture made from a buffer with `newTiledTextureWithDescriptor:` holds the full size only, and the driver made the rest for 8-bit colour alone (8 of 35 cases in the same test, now none).
- **An update of the plugin no longer throws away every lowered shader on disk.** The copies were named by the plugin's build, so any change to it made all of them again.
  They are now named by the text of the passes that make them (`build/lower_passes.sh`), and a test fails if those passes start to use something outside that text (`tools/tests/test_lower_passes.sh`).
  With 24 pipelines and six Core Image filters: a second build of the plugin made none of the 104 copies again (before, all 104, with the same contents). They are made again once, by the first version with this change.
- **`newBufferWithBytesNoCopy:` gives the memory back to the app.** Its deallocator was called with a NULL pointer and length 0, so an app that frees by that pointer leaked every such buffer (36 of 36 in the test; now none).
  It is also called only after the GPU has finished with the pages: before, freeing them early could fail the next submission in the same way.
- **The store of ready pages follows the size of the desktop.** The driver keeps zeroed pages ready so that a new window does not wait for them. The store was always 64 MB, which is
  eight pictures of 1920x1080 but only two of 3840x2160. Once it was empty a page cost 12 us instead of 0.6. It now has room for four pictures of the desktop: still 64 MB up to 2560x1600,
  96 MB at 3200x1800, 128 MB at 3840x2160, never more than 1/64 of the memory (or 64 MB), and it shrinks again with a smaller desktop.
  On the G15 at 3840x2160, with the size set by hand to 128 MB: the first submission over four new full-screen textures took 35.7 ms instead of 51.8, over three 24.6 instead of 31.3; with one or two about the same.
  A size written to `debug.xegfx_vm_pool` stays until the next boot (`-1` follows the desktop again); `-xegfxfixedpool` keeps 64 MB.
- **An ordinary program no longer waits 2 s behind heavy ones** (`-xegfxnoaging`, or `sudo sysctl debug.xegfx_aging=0`, brings the old way back). The GPU's priorities are strict, so the driver moves up what has waited too long.
  It went by the age of the request, and a program with seconds of its own work queued always has old requests. On the G15, five text-recognition programs went over every ordinary app that way, and each new picture of those
  took 2,050 ms (5.7 ms at the priority above); the desktop, at the highest one, stayed at 120 frames a second. Now only a program that the GPU does not serve moves up.
  In a simulated GPU running the driver's own code the wait goes from 2,060 ms to 10 ms, and one that really gets nothing still moves up.
  Measured on the G15 under the five programs, three pairs in turn: the longest wait of an ordinary one goes from 2,066–2,090 ms to 19–67 ms, and in the same 10 s it draws 192–200 pictures instead of 6–75.
- **A switch, off, for the desktop's own work that asks for no GPU priority** (`134217728` in the second number of `xe-live`): it goes one priority above the apps, and WindowServer says in the system log how much it submitted at each. On the
  bench, next to five text-recognition programs, such work goes from 2,054 to 5.5 ms a picture. On the G15 it changes nothing: WindowServer asked for the top priority on both of its queues, in all of its first 8,192 submits.
- **A switch, off, that keeps the memory of dropped pictures for the next ones** (boot-arg `-xegfxvmkeep`, 1/32 of the memory, or `sudo sysctl debug.xegfx_vm_keep=<MB>`). Under the same five programs everything dropped
  went back to macOS and was asked for again, up to 0.45 s in one submission. With the switch it stays, zeroed before each use, and what nobody needed for about 10 s goes back.
  First measure on the G15, three pairs without the switch above: no clear gain. Leave it off for now.
- **The GPU use no longer stops at 0 % after 16 minutes of work.** A sum overflowed at 960.8 s of busy time and `debug.xegfx_busy` stayed there until the next start, so the menu bar of XeGfx Setup showed an idle GPU.
  Seen on the G15, where the counter now goes on past that point; the new sum is also checked for a year of busy time.
- **The list of a new picture's pages is made from memory kept for it** (`-xegfxnovmkpages`, or `sudo sysctl debug.xegfx_vm_kpages=0`, turns it off). The driver writes that list in pieces of 4 KB, 64 of them for a picture of 3840x2160, and trims it
  right after. Each piece was a whole IOKit allocation: on the G15 the list took 1.7 ms to make and 2.2 ms to trim, of the 9.6 ms the pages of such a picture cost. Now up to 256 freed pieces (1 MB) wait for the next picture.
  Tested outside the kernel with the driver's own code, six threads, three sanitizers and seven deliberate mistakes that the test catches. On the G15 (first submission with a new picture, two runs, four passes each): one of 1920x1080 3.0 -> 2.7 ms, one of 3840x2160 9.4 -> 7.5 ms; together with the next item and `-xegfxvmdry` 2.2 and 5.9 ms. Four of 3840x2160 at once do not change (40 ms, 36 to 46).
- **A switch, off, for when the store of ready pages runs dry** (boot-arg `-xegfxvmdry`, or `sudo sysctl debug.xegfx_vm_dry=1`). Four new pictures of 3840x2160 at once are twice the store at 1920x1080, and an app
  that keeps making them never lets it fill. The driver then took the rest page by page, inside the submission, at about 12 us a page; the thread that fills the store does it at 2.8. With the switch the submission first
  takes a block that was just freed and clears it itself, then looks for a new one for up to 0.2 ms; a thread that does not deliver (memory nearly full) is not waited for again for 50 ms, and the driver goes on
  page by page as before. Tested outside the kernel with the driver's own code, five threads, three sanitizers and five deliberate mistakes that the test catches. On the G15 it does not help: 9.5 ms against 9.4 for one picture of 3840x2160, 45 against 40 for four, and one pass at 86 ms with all three switches on. Leave it off.
- **The memory of a new picture is taken a block at a time** (`-xegfxnovmstretch`, or `sudo sysctl debug.xegfx_vm_stretch=0`, goes back to page by page; so does `-xegfxnochunk`). A new picture's pages come from the store 16 at a time, but the driver then
  took them, gave them back and freed them one by one, each with its own locks and table searches: 8100 pages for one of 3840x2160. Now each step handles what is left of the block in one visit
  (16200 searches of the page table become 1529). The list the GPU gets is the same one, entry by entry, and the setting can change at any time. Tested outside the kernel with the driver's own code, six threads,
  the address, undefined-behaviour and thread sanitizers, and eight deliberate mistakes that the test catches. On the G15, measured as above: one picture of 1920x1080 3.0 -> 2.6 ms, one of 3840x2160 9.4 -> 7.2 ms, four at once the same.
- `debug.xegfx_pages` also times the steps around the pages (`sg_table`, `sg_pages`, `sg_shrink`, `sg_trim`, `sg_map`, `sg_free`, `obj_free`) and says how many pages the longest call of each kind had (`max N of P`),
  for the long stalls of [#23](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/23), whose cause is not known.
- The kernel's line about pages it could not take (`userptr hold: prepare`) is now printed up to 8 times per process, not 8 times per boot.
- **The GPU is now taken down before a sleep and brought up after it by default** (it needed `xegfxpm=1` in 0.3.0; `xegfxpm=0` turns it off).
  This is what keeps the GPU from being lost when macOS wakes by itself during a sleep (issue 6). On the G15, a night of 7.4 hours on battery in Deep Idle: down and up nine times, most of them
  maintenance wakes followed by another sleep, no GPU lost, no failed submission, and the same battery use as a night without it (about 1 W). On the ASUS ROG of issue 6 (`46a6`): three sleeps on AC, no GPU lost;
  its last one ended in a full wake by a timer, not in the short maintenance wake that used to lose the GPU. Those runs turned it on with the sysctl. From the start of the boot, with `xegfxpm=1` on 0.3.0, it ran on the same ROG (sleeps of 16 and 53 minutes) and on a Honor MagicBook V14 (`46a6`, two short sleeps), no GPU lost (issue 17); the new default itself was not run yet.
  With S3, on an XPS 13 9320 (`a7a0`, issue 15), the GPU came back but the screen stayed black: see the next entry. Not tried with hibernation.
- **Display 13 (Alder Lake-P and -H, Raptor Lake-P): the pipe's settings survive a night with DC9** (`xefb_power=229376`, off by default). They were read again at every entry into DC9, also in the short maintenance
  wakes where the panel stays off and the last DC9 has already taken them: from the second entry on, zeros were kept and written back when the panel came up (the scaler, gamma mode, chicken bits, VRR and others, 20 registers).
  Now they are read once and kept until the panel has them back. Found by reading the code after the picture came back as eight small copies on an ASUS ROG (`46a6`) at the end of a night with eight such wakes
  ([#17](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/17)); the photo fits a 1920x1200 desktop with the scaler off on that 2560x1600 panel, to be confirmed by the reporter. Choosing another resolution brings the picture back.
  Reproduced and fixed against a model of the registers, not run on a machine. Display 12 is not affected.
- **No extra full-screen copy per frame in the modes that are not the panel's own size** (`xegfxagdc_scaled=0`, or `sudo sysctl debug.xegfx_agdc_scaled=0` and a change of resolution, brings it back).
  The driver told WindowServer that the screen takes pictures of the panel's size only, whatever the mode. In a scaled mode macOS therefore composed into a picture of its own and copied it whole at the end of each frame:
  2.8 ms or more per frame on the G15 with the 3840x2160 desktop, and none in 1920x1080. Now the answer gives the mode's size, as Apple's Tiger Lake driver does. The copy is gone, and WindowServer
  now draws straight into the X-tiled screen, which is faster per pixel. GPU time per frame on the G15 (16 EU, 3840x2160 desktop, 60 Hz, one run each way in the same boot): moving a window 8.5 -> 4.0 ms,
  changing its content 9.5 -> 5.6 ms, resizing it 25.2 -> 16.3 ms (33 -> 47 frames per second). In the panel's own size the answer is the same as before, byte for byte. In daily use on the G15 in 3840x2160, and through a night of 9 hours asleep. Only display 12 has run it.
- **Windows that take longer to draw** (262144 of the second number in `xe-live`, only with 32768, re-read while running; both on by default now). With 32768 WindowServer waits for an app's window instead of the app,
  but a single window that took over 6 ms gave the wait back to the app for half a second. In a 3840x2160 desktop one in ten takes that long, so the app was waiting by itself nearly all the time.
  The limit is now three quarters of the display's frame (6.2 ms at 120 Hz, 12.5 at 60) and one late window is not enough. On the G15 (3840x2160, 60 Hz, a window with text resized without pause, 4 runs each way
  in one process with the installed WindowServer): 42 -> 49 steps and 40 -> 46 frames per second. With a second window moving at the same time there was no gain and no loss. A program that takes 15 ms or more per frame waits by itself, as before.
  No wrong picture in the checks between two processes. A window forgiven for being late and the ones behind it now stay under the 30 ms after which WindowServer reads anyway: at 60 Hz up to 15.5 ms is forgiven, not 25,
  and at 48 Hz one window is on its way at a time, not two (`tools/tests/test_reader_late.sh`).
- **A switch, off, for apps that draw over what their window already held** (524288 of the second number in `xe-live`, read when each app starts). An app's window is linear memory, where drawing costs
  this GPU about four times a tiled image. A window that is cleared first already goes through a tiled image (8192), but one that is only updated did not. It does now, where that pays: the old pixels of the area
  drawn are copied in, and only that area is copied back. Areas do not tell how much is painted, so one command buffer in 8 counts its pixels, and the tiled image is used after two that would gain.
  GPU time of a window of 1920x1080 on the G15, in a test program: three layers over the whole window 4.9 -> 2.1 ms, six 9.8 -> 3.2; at 3840x2160 three 19.7 -> 9.0, six 39 -> 14; one layer is left as it was.
  Same pictures, byte for byte, in five random series of partial updates at four sizes, with copies, compute and the CPU in between. Not tried in real apps yet: 1048576 makes them say in the
  system log how often they draw this way (`log show --predicate 'eventMessage CONTAINS "NVMTL: window:"'`), with or without the switch.
- **A larger desktop (`xeintelfbhidpi=1`) no longer shakes after a sleep** on display 12. Deep Idle puts the display in DC9, which takes the pipe's scaler, and the driver gave back everything but that:
  on the G15 the first sleep with the 3840x2160 desktop came back with a shaking picture, until the resolution was changed. Display 13 already had it. The plane's address, lost the same way, is given back too.
  The change is tested against a model of the registers, and the same sleep was repeated on the G15 (3 minutes, then a night of 9 hours): the log shows the scaler lost and given back both times, and the picture was right.
- **What S3 takes from the built-in panel is given back** ([#15](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/15)). S3 cuts the display's power, and the log of that XPS shows what the driver did not write back: the period of the
  backlight's PWM (zero, so no light), the delays of the panel's power sequencer, the set-up of the port's PHY and the cursor's control register. They are now saved on the way down, whatever power state macOS asks for first,
  and written on the way up in i915's order, each one only if it differs. The PHY and the cursor are touched only after a power cut, which the power sequencer's delays show, so Deep Idle gets no new write:
  in the G15's log eight sleeps with 19 exits from DC9 never changed them, and the model checks that nothing is written then. If DC9 alone takes the PHY's set-up, it is left as before, with a line in the log.
  **Not tried on a machine with S3 yet.** Tested only against a model of the registers (`tools/tests/test_xifb_lost.sh`, with fourteen mistakes planted, all noticed); the register addresses were checked by reading them on the G15.
  That the missing period is what kept the screen black is our reading of the log, not proven. `debug.xefb_sleep_info` counts what was given back and now lists the PHY too.
  On by default; `debug.xefb_restore` (boot-arg `xeintelfbrestore`) picks the parts: 1 power sequencer and PWM, 2 PHY, 4 cursor, 0 for none.
- **Display 12: the pipe's memory bus credits and line time are given back after a sleep**, about 0.6 W less on the G15 whenever the screen refreshes. On by default (bit 8 of `debug.xefb_restore`, now 15); `xeintelfbrestore=7` leaves it out.
  On the G15 a sleep that goes through DC9 leaves the pipe with half its credits (`0x7003c`) and no line time (`0x45270`). i915 sets both at every start of the pipe, and so did this driver on display 13 only. Measured on the G15, one boot, with the screen refreshing all the time (1080p, 120 Hz): before any sleep the package reached C8 (43-45 %, 3.4-3.6 W), after five sleeps it stayed at C3 (4.1-4.2 W). With the panel in self refresh nothing changes (C10 61-62 %, 1.8 W). With both given back, in another boot, the log says that both were lost in the sleep and given back, and the package reaches C8 after it as before it (38-41 % and 3.5 W, against 36-42 % and 3.5-3.7 W).
  Only values that the pipe had on the way down, and lost, are written. Measured on one machine (Raptor Lake-S); the model of the registers has it too. If turned off and on again by hand, do it before the first sleep after a start.
- **Brightness over AUX (`xeintelfbaux=1`): after a sleep the panel is told its level in Linux's order, and asked whether it took it** ([#13](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/13)).
  On the VivoBook of that issue one of four sleeps woke to a black screen, with the link trained and macOS alive. We think the panel did not keep its brightness settings; **that is not proven, and this was not tried on such a panel yet.**
  Now the driver waits after telling the panel who drives it (the time in the firmware's table, 30 ms or more), writes the level before turning AUX brightness on, never turns on below the lowest level, then reads both back and tells the panel again,
  up to three times. If a later brightness change finds the panel no longer listening, it is turned on again. A panel that answers nothing gets one try, not four. Tested against a model of the panel (`tools/tests/test_xifb_auxbl.sh`, with nine mistakes planted, all noticed), where 0.3.0's order ends dark
  if the panel needs 25 ms to get ready. `sysctl debug.xefb_aux_info` counts all of this. `xeintelfbaux=3` goes back to 0.3.0's way; `xeintelfbaux=5` also keeps bit 7 of DPCD 0x344 out (i915 keeps it on a panel that claims SDP colorimetry, as this one does).
  Until there is a picture to show, the panel stays dark. Nothing changes on a panel dimmed by PWM.
- **XeGfx Setup: the button that turns the driver on again clears both start counts.** It gave them to `nvram` in one command, which writes only the first and leaves with an error, so the display's count stayed. The guide said the same command.
- **A quick restart no longer counts as a failed start.** XeGfx counts each start until the desktop has been up for three minutes, and declines the next one if that never came (no Metal, `stage 0`). A Mac restarted in order before that was counted too
  (seen in [#17](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/17), and probably [#26](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/26)). Now a restart or shutdown in order, after about 10 seconds of desktop with no GPU hang, confirms the start,
  in both counts: the display kext keeps its own, and two quick restarts used to turn it off.
  A hang or a power cut still counts. Tested with a pretended clock (`tools/tests/test_gc6_guard.sh`). On the G15 a first version asked for 30 seconds: a restart 15 seconds after the desktop was not confirmed, and the next start had no Metal. With this one a restart a minute after the desktop was confirmed at the shutdown, and the next start came up whole.
- **An update that fails leaves the version that was working.** When a step of `instalar.sh instalar` failed, XeGfx was taken out altogether, with the switches in `xe-live`, and the collection could be replaced by the copy
  made at the first installation, which may be months old. Now everything goes back to what it was before the command, and the collection in use is not touched until the new one is ready. The same for `plugin`, which left no Metal plugin at all,
  and for `voltar`, which now stops instead of using the old copy (from Recovery it still does). Tested in a pretended `/Library` with each step made to fail (`tools/tests/test_instalar.sh`).
- **`instalar.sh mux-voltar` no longer puts old NVIDIA kexts over a NullMoth updated since `mux`.** It says so and changes nothing.
- **A kernel panic when memory runs out while an app takes GPU memory is gone** ("chunk page ... of an empty block is taken"). It was found by reading the code, nobody reported it. The pages that did not fit go back, and are asked for again one by one.
  Tested outside the kernel with the memory ending at each of the 16 pages (`tools/tests/test_xg_chunk.sh`).
  In the same case, but at the first page, the driver tried again for ever with a lock held; now it lets the lock go and waits for memory. Also found by reading, never seen.
- **`debug.xegfx_eb` reads the clock once per submission for the loop over the buffers, not twice per buffer.** Its cost was in every frame, by an estimate of ours about 10 µs. `r_pin` is now the whole loop and `r_fences` stays at 0, so compare `r_pin` with `r_pin` + `r_fences` of older versions.
- **With VT-d on, XeGfx looks at the iGPU's own unit instead of warning that it will not work.** The warning was wrong for most laptops: they describe the iGPU in a unit of its own, and macOS leaves that one alone.
  When the iGPU's memory addresses are translated, which XeGfx does not support, it now stops before starting the GPU and says what to change (`DisableIoMapper`, or VT-d in the BIOS); `-xegfxvtd` starts it anyway.
  Read in Apple's code and tested with tables made for it (`tools/tests/test_xg_dmar.sh`). The first report from a Mac with VT-d on is [#58](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/58): the unit was read right, and the GPU still did not start, for the next reason.
- **With VT-d on, the driver took ordinary memory for the GPU's registers** ([#58](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/58), a Dell Inspiron 13 5320, `46a6`: `timed out waiting for forcewake ack request`, stage 4). New since 0.3.2-beta.2. It works on the G15 with VT-d on. The owner of that laptop found the same cause: with VT-d kept from macOS (`DisableIoMapper`), 0.3.1 works there. The fix itself is not yet confirmed on it.
  The driver asked macOS for the address of the GPU's registers in a way that, with VT-d on, answers with an address made up for DMA (`0x100000000` there, where the registers are at `0x4010000000`). What it wrote for the GPU went to whatever memory is at that address.
  Now it asks for the registers' own address. With VT-d off, or `DisableIoMapper` on in OpenCore, both are the same and nothing changes. Tested outside the kernel with the numbers of that report (`tools/tests/test_xg_bar.sh`), and on the G15 with `DisableIoMapper` off and the NVIDIA driver off: the old call gave a wrong address there too (for the sound card, `0x100000000` in place of `0x4013000000`), the driver used the right ones, and the picture, WebGL and video tests passed. Sleep with VT-d on was not tested.
- **Compute shaders that work with SIMD groups give the right numbers** ([#19](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/19)). The driver tells apps that a SIMD group has 32 threads, but Mesa built many of
  these shaders for 16: `simd_sum(1)` answered 16, and a product of two `simdgroup_float8x8` was wrong in all 64 values. A shader whose result can depend on the width is now built for 32; every other shader keeps the width Mesa chose.
  Products of `simdgroup_half8x8` did not build at all, for want of matrix hardware; they are now made of ordinary operations. And three convolution shaders for matrix hardware (`nvconvm3_s`, `m4_s`, `m5_s`) are no longer tried on Intel, so their messages are gone.
  Tested on the G15 (`g15/medir/grupo32.m`, `grupo32-meio.m`): every product right in groups of 32 to 128 threads, and the other compute benches give what they gave. Speed: the same in Apple's blur, Lanczos, median and matrix shaders, and in our nine small shaders from 2% slower (matrix products) to twice as fast (prefix sums).
  On by default: `NVMTL_SIMD32=0` (with `NVMTL_PROCESS_ENV=1`) or 65536 added to the second number in `xe-live` goes back. Shaders are not compiled again after the update.
  Going back really goes back: a half matrix product cached while the switch was on is translated again, not run at the wrong width (62 of 64 values were wrong).
- **A release build can time WindowServer's passes**, to see where the GPU's time goes while a window moves: 131072 added to the second number in `xe-live`, which only root can write. Off by default, and it stops by itself after two minutes.
  The log is `nvmtl-passtime-<pid>.log` in WindowServer's temporary folder; `g15/medir/passadas-janela.sh` turns it on, reads it and puts the file back. Until now this needed a development build.
- **With the HiDPI modes on (`xeintelfbhidpi=1`), System Settings lists the panel's own size twice**: the shrunk 4K desktop and the plain 1x mode, as "low resolution". It showed one line for both,
  always the 4K one. Confirmed on the G15. `xeintelfbhidpi=3` keeps the old list.
- **The start guard also works with `xegfxboot=1` alone** ([issue 34](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/34)). An EFI made by hand from the README had no `-xegfxteste`, and the service that
  confirms a good start did nothing without it. The kext counted every start and nobody confirmed them, so after a few restarts the driver stayed off, with nothing wrong. XeGfx Setup adds both arguments.
- **A 1080p H.264 file could lose pictures when a command-line tool wrote it with Apple's software encoder allowed.** Apple's encoder resizes 1080 lines with Metal, which loaded our plugin in the middle of the first session;
  the next session was ours, and a tool that takes the headers from one and the pictures from the other (`ffmpeg -allow_sw 1`) mixed the two. With a program that does the same, 9 of 10 pictures decoded; now 10 of 10. Such a program keeps Apple's encoder.
  With NullMoth's plugin for an NVIDIA GPU beside ours the mix can still happen, with its encoder.
- **`ffmpeg` can use the Intel encoder:** `DYLD_INSERT_LIBRARIES=/Library/GPUBundles/nvmtl-xe/libnmxvt.dylib ffmpeg ...`. Without it a program that never touches Metal gets error -12908
  ([#35](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/35)). Checked with a small program that asks for a hardware encoder: 0 of 4 sessions before, 4 of 4 with it. Not yet run with `ffmpeg` itself; a signed app with the hardened runtime ignores the variable.
- **`-xegfxairplay`, off by default, not yet run on a Mac:** makes VideoToolbox look at the GPU for each H.264 session, so that AirPlay mirroring finds the Intel encoder ([#35](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/35)).
  It takes effect from the second mirroring after a start; the first one still goes through Apple's software encoder. In a test program: about 5 ms a picture instead of 0.4 s.

## rodgod-rr 0.3.0 (Dell G15 5530, `8086:a78b`, macOS 26.7.3)

**After updating:** the shaders are compiled again, so the first start and the first use of each app can be slow. This is normal.

Compared with 0.2.1-2. In short: AMFI can stay on, a beta moves the built-in display to the NVIDIA GPU and back without a restart, memory no longer grows with every GPU submission, XeGfx starts by itself where it used
to give up after a minute, and the desktop and the apps use less CPU. **If you run v0.2.2-beta.1, update:** it can lose what a compute kernel writes to a shared surface.
A new `xe-live` file is not needed. If you already have one, its numbers stay in charge: delete it to get the defaults.

### New

- **AMFI can stay on: XeGfx Setup signs the driver with a key made on your Mac** ([#10](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/10)).
  It uses AMFIAnchor by b00t0x and rcodesign, both inside the app, and works on a test EFI. The app takes `amfi_get_out_of_my_way` out by itself, once AMFIAnchor accepts the key
  and every installed driver has a certificate. **Done from start to end on the G15, from a USB stick**: installed with the key, argument taken out, started with AMFI on, updated (the app
  chose the key by itself) and started again, with Metal and no refusal from AMFI. Not tested: other Macs, and an internal disk's EFI. A Credits tab names the projects inside the app.
- **Beta: on a laptop with a display mux, the built-in panel can be moved to the NVIDIA GPU and back while macOS runs; off by default** (`xegfxmux=1`).
  It works on the one laptop it was written on and **needs more testing**, on other laptops above all; 0.3.1 is meant to bring the tests that are missing.
  `sudo /Library/XeGfx-G15/xegfx-mux nvidia` moves the panel and asks for a number shown on the screen: without it, or if the NVIDIA GPU shows nothing for 20 seconds,
  the panel comes back by itself. `intel` brings it back, `status` says where it is, and a restart always begins on the Intel GPU.
  **The NVIDIA side needs NullMoth kexts that can take the panel after the start.** The official 3.4.1 cannot, so this release brings two of them, `NVRM` and `NVRMFB`, changed by us from 3.4.1
  (folder `nullmoth-mux`, with their licence). `instalar.sh mux` puts them in place of the official ones and keeps a copy; `instalar.sh mux-voltar` brings that back. They are not made or
  supported by NullMoth. Boot arguments: `nvfbmuxpanel=1 nvrmmux=1 nvrmacpibl=1`. Without them these kexts should act as 3.4.1 does: that is our reading of the code, and one start on the G15 without them had Metal on both GPUs and no new error. One difference:
  values given in `nvregdwords` now take effect (3.4.1 reads them all as 0).
  The mux moves through the ACPI methods NVIDIA defines (`MXDS`, `MXDM`), only in hybrid mode and only with the Intel picture stopped. The firmware's own GPU setting is only read,
  never changed, and older laptops where `MXDS` means the opposite are left alone.
  Tested on a Dell G15 5530 with a NullMoth of our own: picture, brightness, 120 Hz, video, screen recording, a game, a TV next to the panel, display sleep, sleep with the lid
  closed (PC10 99 %), and a restart from the NVIDIA side. Not tested enough: sleep with an external monitor connected, and long use. Not tried: any other laptop.
  In early versions the picture sometimes froze on the way back to the Intel GPU, and changing the refresh rate freed it; not seen again since self refresh waits for macOS's first frames.
- **XeGfx Setup: a Mux Switch tab**, for laptops with an Intel and an NVIDIA GPU. It says what is missing, installs the two kexts, and has a button that turns the mux on and off. After the change it asks,
  on the built-in display, whether to stay; without an answer in 30 seconds the display goes back to the Intel GPU. The same tab can show the NVIDIA GPU in the menu bar: core, memory and video
  usage, or **GC6** while it sleeps in GC6 (the official NullMoth 3.4.1 does not have it), with its own layout and colours. Reading them does not wake the GPU.
- **Coming in 0.3.1: GC6 for the NVIDIA GPU, so that it powers down when no app uses it. It is in tests and not part of 0.3.0.** It works on the Dell G15 5530, with kexts
  written for that laptop. The two NullMoth kexts of this release already carry the code, but it is off: please do not turn it on by hand yet. What is missing is to try it without those
  laptop-specific kexts and on other laptops.
- **Brightness of OLED panels, over the display cable; off by default** (`xeintelfbaux=1`). A panel without a PWM signal had no brightness control and macOS took it for an external
  display. The driver can now set its level over the AUX channel, in Intel's way (nits, up to what the panel's EDID gives for a full screen) or VESA's, whichever the panel has, and tells it
  everything again after a sleep that cut its power. Worked out by @itspavankumar on an ASUS VivoBook with a Samsung OLED (issue 13), who sent the first version; rewritten here so that each write
  finds the channel awake, nothing is written to a panel without power, and a test with a model of the panel covers it. **This version has not run on an OLED panel yet.**
- **An app can ask for the Intel GPU by its ID when it opens a video session** (VideoToolbox's preferred and required GPU, for decoding and for encoding).
  Before, asking for a GPU either failed or was ignored. On the G15 a decode session asked for by ID opened on the Intel GPU.
- **App: IntelHybridCores 0.5.2** in place of 0.5.1. A stick that already has an older one gets the new one, and undo brings the old one back. The monitor names LP-E cores (Panther Lake, with `-hclpe`).
- **CpuTopologyRebuild: the app and the guides now say to use IntelHybridCores in its place** ([#7](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/7)).

### Sleep

- **DC9 during system sleep on Alder/Raptor Lake-P, U, H and N (display 13), for testing; off by default** ([#9](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/9)).
  A Latitude 7430 (`46a8`) sleeps with the panel off but stops at PC8, as the test laptop did while its display had no DC state to enter. DC9 was limited
  to display 12; display 13 now has its own sequence, in i915's order: four DBUF slices, the CDCLK PLL, then the wells of pipes D to A, 2 and 1, and
  back. It needs `debug.xefb_power` 229376 (panel off, reference clock, DC9). It does nothing in a sleep where another pipe runs. **It works on a Latitude 7430**
  (`46a8`, on battery): in two sleeps of 10 minutes the package was in PC10 for 98 and 99 % of the time, the chipset reached SLP_S0 for almost all of it, and the picture came back both times. Not tried there: a whole night, AC power,
  external screens. It also runs on an ASUS ROG with `46a6` ([#6](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/6), on AC): in two sleeps of 6 minutes the display wells were off and the picture came back, but something else keeps that
  laptop's package at PC2. Display 12 is unchanged.
- **The GPU can be taken down before a sleep and brought up after it, as Linux does; off by default** (`xegfxpm=1`, or `debug.xegfx_pm=1` while awake).
  Until now macOS never told the driver about a sleep. After one that cuts the GPU's power (S3) its firmware and settings were gone, and after a deep idle the desktop could
  use the GPU before it was back; either way it was lost until a restart (issues 6 and 15). With this on, the driver waits for the GPU to finish, stops its firmware and
  interrupts, holds back whoever wants to use it, and on the way up waits for the GPU to answer, puts back the memory map if it was lost, resets it and loads the firmware again.
  `debug.xegfx_pm_test` does the whole way while awake (2: with the GPU reset in between), `debug.xegfx_pm_info` tells how it went.
  Run awake on the G15 (UHD, display 12) with a program checking its own sums on the GPU: six times down and up, three of them with the GPU reset in between, 19807 submissions,
  no error and no wrong number or pixel; about 150 ms down (mostly the wait for i915's last reference) and 5 ms up. Then one real sleep (Deep Idle with S0ixStandby and DC9, 261 s): 7 ms down, 4 ms up,
  PC10 99 %, picture and GPU fine. Later 15 and 6 minutes with macOS waking by itself for maintenance in between, the case that loses the GPU in issue 6: GPU fine, 56 of 56 test images right.
  **Not tried on a machine whose sleep cuts the GPU's power (S3)**, nor with hibernation.
- **`xegfxpm=2`: the same, and the GPU's PCI function goes to D3 for the sleep, as Linux leaves it; off by default** (or `debug.xegfx_pm=2` while awake).
  Until now it stayed in D0 even with the GPU and the display core down. macOS is asked for it only once both have gone down without an error (needs `-xefbsleep`
  and DC9 in `xeintelfbpower`), and has the device back in D0 before either comes up. It worked in two sleeps on the test laptop, with a maintenance wake in between,
  but its chipset still does not reach SLP_S0, so the GPU is not what holds it back there; nothing gained is known yet.

### Fixed

- **Native start: no more giving up after 60 seconds.** The driver turned the display pipe on only if WindowServer opened the display within a minute.
  When it came later, the pipe stayed off for the whole boot and every WindowServer aborted after 10 seconds ("Failed to create MetalDevice"), which
  looked like a hang at the Apple logo ([#6](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/6)). It now waits up to 30 minutes. Booted on the G15, where
  WindowServer comes in time anyway. On the laptop with the problem (`46a6`) the owner reports one clean start of v0.2.2-beta.1, the first one composed
  by the GPU without starting it by hand, and no abort. Square window shadows and stepped edges on windows being minimized are gone there too.
- **GPU hang after switching to the native size ([#6](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/6)).** The driver kept its own memory
  clear of the screen image by the size of the current mode. Started by hand in a smaller size (1920x1200 on a 2560x1600 panel), it reserved 1200
  lines only; the native size then drew over the memory after them. It now reserves the whole panel. Checked against simulated registers
  and booted on the G15 in its native size; a start in a smaller size is not tested yet.
- **A boot where XeGfx keeps itself off now shows a picture.** After a start that nobody confirmed, XeGfx declines the next one, but our display driver came up all the same, and on a
  laptop with a second GPU WindowServer waited for a display pipe that never came: the Mac stayed at the Apple logo (seen twice on the G15). The display driver now declines too, and
  Apple's basic framebuffer drives the panel for that boot, without brightness keys. The boot after it tries again, as before. Not seen in a boot yet.
- **A confirmed native start is now written to NVRAM as zero, and at once**. It was deleted before, and a deletion only reaches the chip with a clean
  shutdown: after a power cut the next boot could leave the driver off, without Metal.
- **GarageBand and other apps that may open any file ([#8](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/8)).** The sandbox let GarageBand open
  `/dev/dri/renderD128` and then refused every ioctl on it, so the driver found no Intel GPU: with no other GPU the app closed at launch. libdrm now
  tests the descriptor and, if it is refused, opens the GPU through IOKit, as it already did for other sandboxed apps. GarageBand 10.4.15 now opens the
  Intel GPU on macOS 26.7.3; not yet run on macOS 15 or on a Mac with no second GPU.
- **GPU submissions no longer leave kernel memory behind** (from [WTLIntelGfx #59](https://github.com/watchthelight-labs/WTLIntelGfx/pull/59)).
  Every request made an XNU thread call for its watchdog timer and nothing freed it: 8,000 submissions left 8,300 to 9,900 blocks of 128 bytes on the
  test laptop (`g15/medir/vazamento.sh`). All timers now share one sorted queue and one thread call. On the
  same laptop 8,000 submissions now leave 140 to 360 blocks, about what the idle system changes by itself.
- **The thread table empties itself** (from [WTLIntelGfx #60](https://github.com/watchthelight-labs/WTLIntelGfx/pull/60)). It had 4,096 entries that were
  never given back, and a full table was a panic. A thread now has an entry only while it is inside the driver; this fork's own ways in (sandboxed apps,
  the zero-copy screen, clock and usage) do the same. `debug.xegfx_threads` shows how many are in use: 54 on the test laptop
  before and after 24,000 submissions; the old table had grown to 612 in 28 minutes.
- **A shader function could stay missing for good.** The first time a library is seen, its functions are listed in a record on disk. If one of them
  could not be read at that moment, the incomplete record was kept, and in every later process that function did not exist: its draws came out with
  no fragment shader, or an app could not find its kernel. Incomplete records are no longer stored, and the old ones are ignored. Found on the test bench; no
  report is known to come from it.
- **With two GPUs, a window the other GPU drew is no longer shown as it was before.** NullMoth keeps what the NVIDIA GPU draws into a shared surface in that GPU's memory and only marks the
  surface; its pages get it when the CPU locks it. This driver took the pages as always up to date, so a glass panel could lose its shape once the display was back on the Intel GPU, and
  an old copy could come back over a newer drawing. Now a surface the other GPU has held is brought up to date once per change before it is read or written, after waiting up to 10 ms
  for the other GPU to finish. With two processes, one on each GPU, 400 wrong reads in 400 became 1 or 2, mostly the first one while the NVIDIA GPU was waking. Always on; nothing changes with one GPU.
- **Command-line tools no longer get two different HEVC encoders.** A tool that does not use Metal got Apple's encoder in its first session and the Intel GPU's
  from the second on (seen on the G15); ffmpeg takes the headers from one session and the pictures from another, so its file could be unreadable. Such a
  tool now keeps Apple's encoders. Apps are not affected. On the G15 three sessions in a row all got Apple's encoder.
- **A kernel's writes to a shared surface no longer get lost.** When an app read a surface first and a compute kernel wrote it through a new texture within
  1.5 s (or at once, when the first texture was still alive), the write went nowhere. The texture kept for the next frame, new in v0.2.2-beta.1, made it
  likely, so **v0.2.2-beta.1 has this fault**; `xe-live` without bit 2097152 avoids most of it there. Found by reading the code; `g15/medir/guardar.m` shows it (10 of 14 cases before, none now).
- **Display 13 (Alder Lake-P, Raptor Lake-P): the panel's linearization table is written whole.** It has 129 entries there and the driver wrote 33, as on display 12,
  so the rest of the curve was whatever the hardware held. Seen when macOS gives the pipe a linearization, that is, with a colour profile that needs one. Found by @rodrigosalesf (issue 14).
- **A process that ends while it waits for the GPU can end**. The waits that look only at `signal_pending()` never saw a signal: the process slept on, or
  kept a core busy, until the GPU answered. Not seen on the test laptop; the wait loop is tested outside the kernel (`shim/tests/t_signal_pending.c`).
- **Four fixes in Mesa.** Three come from Mesa itself after our version: drawing to new targets with the same shader could keep the old map of outputs; shaders that need
  1 and 2 KB of scratch memory shared one buffer, too small for the second (a hang on Tiger Lake); the compiler could write past a block of its own.
  The fourth follows Intel's manual: a multisampled target of 8 or 16 bits per sample is no longer cleared the fast way, which can hang. The images of the test scenes are the same as before.
- **Five small fixes from Linux in the kernel driver**: a buffer's record is freed only after nobody can still be reading it (a rare use after free under many binds);
  two error paths of a submission; an answer from the GPU's firmware about a context that did not ask for one; and a leak when memory runs out while a buffer gets its pages.
- **Smaller fixes from the same pull requests and #55**: destroying a GPU sync object twice no longer panics, a spinlock is free before its owner can be
  switched out, a wakeup sent while another waiter times out is not lost, a wait that signals may interrupt uses XNU's value for it, and an ioctl
  by number checks its owner under the lock that takes the file.
- Smaller fixes: the `xe-live` file is read again when it is caught half written; the panel's tiled surfaces are followed through more than 16 display mode
  changes; with the vblank wait turned off a tiled frame is copied as such.

### Faster, on by default

- **Constant tables read as one block (switch 512, on by default for WindowServer).** Metal shaders read their constants through a pointer, a field at a time and
  often in different branches; on this GPU, which has no LSC, each field was a memory access per pixel. A new Mesa step (`intel_nir_merge_constant_tables`)
  joins the reads that share a uniform pointer into block reads of up to 64 bytes. QuartzCore's video colour conversion goes from 41 accesses to 9 per
  pixel and, in a bench, from 3.25 ms to 0.95 ms per pass, with identical pixels in nine colour combinations. Other CoreAnimation shaders change little.
  On the G15, with a 1440p YouTube video playing, WindowServer's GPU work fell by about 13 % (342 to 297 million cycles per second); window and
  fullscreen animations did not change.
- **Window textures are kept for 1.5 s and used again (`xe-live` bit 2097152, now on by default).** During animations WindowServer wraps the same
  window surfaces in new textures again and again, and each wrap was a new GPU object whose pages had to be held from scratch: about 340 MB per
  opening of Mission Control on the G15, for some 41 MB of windows. The last 24 textures (256 MB at most, per process) now stay for 1.5 s after their last use. On the G15 with
  Mission Control: 90 % fewer new objects, 93 % less memory held, 83 % less time finding the memory of a submission and 29 % less WindowServer CPU per submission; in full
  screen the memory held falls by about 90 %, and frames per second are about the same. A test with three threads wrote, drew and replaced 90 surfaces
  and read no old content. If a `xe-live` file already exists its number decides: delete the file to get the new defaults.
- **App memory held in blocks (on by default).** Memory an app shares with the GPU was registered page
  by page: on the G15, opening Mission Control, about 520 pages and 300 us of every GPU submission. Now contiguous pages are one
  entry, and the rest is done in batches with one lock and no allocation per page. On the G15 a page costs 0.13 us
  instead of 0.34, and finding the memory of a submission takes 45 % less CPU with Mission Control and 37 % less in full screen; frames per second
  did not change there. No contiguous pages were found, so all of it comes from the batches. Tested outside the kernel with threads holding and releasing
  overlapping ranges in both modes (address, undefined-behaviour and thread sanitizers). `debug.xegfx_pages` also counts the contiguous stretches (`hold_segs`). To turn it off: `sudo sysctl debug.xegfx_hold_block=0`, or the boot-arg `-xegfxnoholdblock`.
- **Apps spend less CPU on every frame**. The memory of the command lists is mapped once and kept, as WindowServer already did, instead of being mapped and
  unmapped for each list: 15 kernel calls less per frame and 13 % less CPU in the CoreAnimation test (4.3 -> 3.7 ms per frame), same images.
- **Two kernel calls less for every submission**. The kernel now says with the wait itself that the work ended without an error, so Mesa
  asks for the reset statistics only when it did not (and once a second), and the fences of finished submissions are used again, 16 reset at a time. A small
  submission costs 12 % less CPU (90.9 -> 79.8 us); a simulated GPU failure is still reported by the wait that meets it. The second number of `xe-live`
  with 64 goes back to the old way.
- **One CPU mapping per memory slab (second number in `xe-live`, bit 1, on by default for WindowServer).** Mesa mapped and unmapped the memory of every batch buffer, in every frame. On
  macOS each of those is a call into the kernel. The slab is now mapped once and its pieces point into it. In a CoreAnimation bench the CPU time per
  frame fell from about 4.0 to 3.7 ms, with identical pixels. On the G15 with a video playing, WindowServer uses
  about 5 % less CPU per composition (few samples).
- **Faster shader pipeline creation.** A CoreAnimation pipeline whose code is already cached takes about 2.5 ms instead of 17: two scans of the
  whole module are gone, and the lowered module is kept on disk (`NVMTL_LOWERCACHE_OFF=1` turns that off). Same images in every test.
- **The first drawing of each app after a restart no longer stalls for half a second.** The driver keeps the checksum of each Metal library so as not to read it whole again, but the note held the
  disk's number, which macOS gives anew at each boot. Every app then summed QuartzCore's 160 MB again: 0.47 to 0.74 s in the first window animation, against 0.02 with the note. It now holds the
  volume's UUID. Tried on the bench with a volume that came back under another number: 474 ms before, 124 after. Each app still does it once after this update.

### Faster, off by default

The G15 has used most of these for one or two days, and they changed no image in our tests. They are off because no other laptop has run them. Most live in one file, `/Library/GPUBundles/nvmtl-xe/xe-live`: its second number is the
sum of the values below. This turns on everything the G15 uses, except the tiled screen, which has only been tested on display 12. Restart after it:

```
echo "1981833728 64387" | sudo tee /Library/GPUBundles/nvmtl-xe/xe-live
```

`sudo rm /Library/GPUBundles/nvmtl-xe/xe-live` goes back to the defaults.

| Value | What it does |
|---|---|
| 1 | One CPU mapping per memory slab in WindowServer. On without the file; keep it in the sum |
| 2 | No generic CoreAnimation shaders |
| 4 | The screen painted in a tiled image during animations. No net gain in WindowServer: leave it out |
| 8 | The display's own surfaces in X tiles. Tested on display 12 only |
| 128 | Small tables that grow, in apps: less memory and a faster first use |
| 256 | App windows cost less GPU while they are resized |
| 512, 1024 | The GPU's clock follows short loads: 512 in WindowServer, 1024 in apps. The G15 uses 512 |
| 2048, 4096 | Faster copies by a compute program: buffers, tiled images |
| 8192 | An app's own window drawn in tiles first |
| 16384 | Lighter barriers in Mesa |
| 32768 | An app does not wait for the GPU at each update of its window |
| `xegfxboost=1` | A boot argument: keeps the GPU clock up during window animations |

- **App windows cost the GPU about half as much while they are resized; off by default** (bit 256 of the second number in `xe-live`).
  Core Animation's shaders declare the window they draw into as something they also read, and mostly never read it. The driver took the declaration
  as a read: it copied the whole window, waited before each draw, and painted the background twice. Now it looks in the shader for what the result can
  really depend on, copies the window only for a draw that samples it, and leaves out what a later fill hides. A shader it cannot follow is treated as before.
  On a UHD (16 EU, 700 MHz), GPU time for each step of a resize: an empty window from 3.9-4.4 ms to 1.8-2.5, a window full of text from 4.4 to 2.8.
- **An app no longer has to wait for the GPU at each update of its window; off by default** (32768 of the second number in `xe-live`, re-read while running).
  Nothing in the kernel makes WindowServer wait for what an app is still drawing, so every app waited for its own drawing, twice, before handing the window over. With this, WindowServer
  waits for the windows it is about to read, and only when they are not ready; the app goes on to its next frame. Only for layers CoreAnimation draws itself, whose last updates took under 6 ms,
  and while WindowServer says that it waits. An app that reads its own layer with the CPU (`renderInContext:`) still waits. On the bench (UHD, 16 EU): an app stays 0.5 to 0.8 ms in a submit
  instead of 3.2, and drawing a layer takes 1.0 ms instead of 3.5. Two processes, one drawing and one checking every pixel: no wrong frame in 400, against 57 in 60 without the wait.
  On the G15 at 120 Hz, a window full of text, on and off three times each in the same start: growing went from 51 to 58 frames/s, a steady resize from 79 to 87, shrinking from 79 to 82,
  and in the steady resize 66 % of the frames stayed a single refresh instead of 49. No frame lost. At 60 Hz nothing changes: the display is the limit there.
- **An app's first use of the GPU costs less than half as much; off by default** ( add 128 to the second number of `xe-live`).
  Every app that drew with the Intel GPU made its tables at full size and wrote all of them, and read QuartzCore's whole 160 MB shader library into its own memory.
  Now the tables start small and grow, and a library on the read-only system volume is mapped. On the G15 a small Metal program starts in 107-119 ms instead of
  211-250 and holds 54 MB instead of 192. A CoreAnimation window holds 117 MB instead of 408, and its first zoom, which stopped for 0.82-0.85 s, now runs in 0.33-0.35 s.
  Same images in the test programs, and in daily use on the G15 since December 23. Searching a shader's text for function tables is also faster, always.
- **`xegfxboost=1` keeps the GPU clock up during window animations; off by default**. The GuC leaves the clock near 700 MHz for work that
  comes in short bursts. The floor that `debug.xeaccel_boost` already had can now be turned on at boot, and can stop for a load that stays late, such as a
  video. On the G15 (AC power, a text window changing size) the app made 68 to 70 steps a second instead of 50 to 51, the same as with the clock fixed at 1450 MHz,
  and the display got 77 to 80 frames a second instead of 59. With a 30 fps video the
  clock goes up two times a second for single late frames; the GPU itself used 0.4 to 0.5 W with it and 0.4 W without (AC power). The cost on battery is not measured yet.
- **The GPU's clock can follow short loads; off by default** (512 of the second number in `xe-live` for WindowServer, 1024 for the apps; read when each starts).
  An animation at 120 Hz keeps the GPU about half busy at 700 MHz, and its firmware sees no reason to go faster. Mesa has a hint for that, which a mistake
  in Mesa kept from working with i915; it is fixed here. On a UHD (16 EU), a load that took 5.10 ms of every 8.33 takes 2.46, for about 0.4 W more; one of 3.43 ms takes 2.40.
  Below about 30 % of load nothing changes. With WindowServer on the G15 it raises the clock from about 730 to 1160 MHz and minimizing from about 55 to 70 steps/s; together with the driver's own
  boost for late frames (`xegfxboost`) it adds nothing clear, so one of the two is enough. Not measured with video or on battery.
- **Faster copies, by a small compute program; off by default** (second number in `xe-live`, every process, read when it starts, by WindowServer at any time: 2048 for buffer to buffer, 4096 for
  a tiled image to a window's memory or to a buffer). Mesa makes these copies by drawing into linear memory, which this GPU does slowly. On a UHD (16 EU) at 1450 MHz: 64 KB
  from 19.6 to 9.9 us, 16 MB and up from 11 to 23 GB/s; a full-screen window drawn once and shown, 1920x1080, from 2.55 to 1.72 ms, one of 1336x851 from 1.43 to 0.97.
  Below 4 KB or 200x150 the old way stays. Every byte compared with the old way in 50 windows, 11 buffer copies and 126 copies asked by an app.
  In real use the gain does not show: on the same G15 and the same start, leaving full screen went from 111 to 114 frames/s, and entering it and a window that grows or shrinks stayed the same.
- **An app's own window drawn in tiles first, as WindowServer's already is; off by default** (8192 of the same number). It pays with 4096 on:
  with both and the barriers below, a window of 1339x851 drawn once takes 0.84 ms of GPU instead of 1.61, one of 641x403 0.22 instead of 0.39.
- **Lighter barriers in Mesa; off by default** (16384 of the same number). A barrier no longer throws away the shaders' cache and the table of the colour compression, which only change
  between submits. Mesa did the same after our version. 1 % less GPU time in a scene like the desktop's (6.70 to 6.63 ms).
- **WindowServer can draw the display's own surfaces in X tiles** (off by default; bit 8 of the second number in `xe-live`, read again while it runs).
  WindowServer keeps one texture per panel surface, so each surface is put in the other layout once, in place, when nothing uses it, and the texture
  changes image; turning the bit off puts it back in rows. On the bench a composited pixel goes from 0.75-0.84 ns to 0.21-0.40 and every image is identical,
  also in 30 random sequences with 666 layout changes in the middle. In WindowServer (i5-13450HX, 1920x1080 at
  60 Hz, GPU clock held, 9 rounds each way, `g15/ab-tela-blocos.sh medir`) the GPU draws 25% less time per entry into full screen (287 ms to 214) and
  12% less leaving it (288 to 253); the frame rate stays the same (54 to 55 and 58). 2640 frames were scanned out tiled, none copied, none lost. One sleep of three minutes
  with the switch on came back with a normal picture. In daily use on the G15 since December 23.
- **The display can scan out X-tiled frames** (off by default). The GPU writes a composited pixel into
  X tiles in 0.20 to 0.37 ns, against 0.79 into the linear surface used today (bench, i5-13450HX). XeGfxIntelFB now switches plane 1 between the two
  layouts frame by frame, XeGfxAccel keeps which panel surfaces are tiled and turns such a frame back into rows when it has to copy it.
  `debug.xeaccel_flip_test=17` shows a tiled copy of one frame for 5 seconds (`g15/tela-blocos-teste.sh`). On the test laptop's
  panel (i5-13450HX) that frame was shown and the display went back without an error.
- **Generic CoreAnimation shaders can be turned off** (off by default; bit 2 of the second number in `xe-live`, read when WindowServer starts).
  The first frames of a new effect use a very large generic shader: two passes of the first full-screen exit after a boot took 138 and 84 ms, and
  1.7 ms once specialised. With the switch the specialised shader is made at once. After an update that empties the shader cache, the first use of an
  effect can take longer.
- **The screen painted in a tiled image during animations** (off by default; bit 4 of the second number in `xe-live`, read again while WindowServer
  runs). The display surface is linear, and a frame of a window animation paints it in 5 to 10 passes. With the switch, those passes and the blurs
  that read them share one tiled image, and only the area that changed is copied back. On the bench, frames of this kind take 40 to 60% less time and
  every image is identical, also with random mixes of reads, blits and clears in the middle. It is used only while recent frames would have gained,
  since a frame with a single pass costs more this way. First run in WindowServer: it entered only 46 of 1495 frames, because WindowServer reads the
  screen inside the pass that paints it, and that read needed the surface itself. That read now uses the tiled image as well (a bench frame of this
  kind: 6 ms of GPU time down to 2, identical image). Run again in WindowServer: used in 534 of 1825 frames, no net gain
  (7% less GPU time entering full screen, 8% more leaving, the same frame rate), so it stays off.

### Display quality, off by default

- **The pipe can round and keep precision as Linux sets it; off by default** (`debug.xefb_pipe_misc=1`, or `xeintelfbpipemisc=1` in the boot arguments; display 12 and 13).
  Firmware leaves truncation and the full precision of the pipe off, and Linux always turns them on for a desktop. The depth and the dither chosen for the panel are not touched.
  For banding in gradients, mostly on panels of 6 bits; also from issue 14. Not compared on a panel yet.

### Not tested

- Everything above was measured on one laptop, a Dell G15 5530 (display 12, 16 EU), unless the entry names another. On other GPUs only what their owners reported is known.
- macOS 15 has not been tried with this version.

## rodgod-rr 0.2.1-2, memoji fix (Dell G15 5530, `8086:a78b`, macOS 26.7.3)

**After updating:** the shaders are compiled again, so the first start and the first use of each app can be slow. This is normal.

- **Memoji thumbnails without a head.** In the Memoji editor of macOS 26, many thumbnails showed only eyes, mouth and hair. The plugin came from
  the NVIDIA driver and kept two copies of every Managed buffer, one for the CPU and one for the GPU, joined by the ranges an app reports as
  changed. Apple's VFX does not report the 64 bytes that place each mesh. That usually went unseen, because our upload covers everything between the first and the last
  change; when another submission split that range, the GPU read zeros and the mesh was gone. The Intel GPU has no memory of its own, so a Managed buffer is
  now a single copy, as Shared ones already were. In a bench on the G15 (`g15/medir/memoji-miniaturas.m`): 25 of 48 thumbnails without a head
  before, 0 of 58 after; and in an avatar edited step by step, 48 of 52 previews differed from a fresh drawing before, 0 of 57 after. Seven other image benches
  give the same pictures, and a composition bench runs at the same speed. Apps with this kind of buffer also skip a copy and use less memory; not measured.
  To go back to two copies: `NVMTL_MANAGED_SYSMEM=0`, or bit 32768 in `xe-live`.
- XeGfx Setup accepts versions like 0.2.1-2. **The app from 0.2.1 does not**: it says that GitHub's answer was not as expected. Download the new app once.

## rodgod-rr 0.2.1 (Dell G15 5530, `8086:a78b`, macOS 26.7.3)

**After updating:** the shaders are compiled again, so the first start and the first use of each app can be slow. This is normal.

0.2.0 was withdrawn the day it came out: it had everything below but the second Memoji fix (expressions and hair layers).

- **XeGfx Setup, an app** ([guide](docs/APP.md), source in `app/`). It names the real CPU and GPU, says what suits them, diagnoses the setup, installs
  and updates the driver, prepares a test EFI on a USB stick (XeGfx, IntelHybridCores, other kexts, boot arguments) and makes a rescue stick with
  "turn off" and "turn on again" entries in the OpenCore menu. It also monitors CPU, GPUs and memory, in a window and in the menu bar. English and
  Portuguese. Run on the G15 only. On it, the app made a rescue stick and installed 0.2.0, which started and runs. Starting from a stick made by the app has not been tried.

- **Human Memoji crash on macOS 15** ([#2](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/2)). SceneKit's wrap deformer, which
  fits hair and accessories to a head, reads its weights as `ushort2Normalized`. The translator refused every 8- and 16-bit format in a compute
  stage-in but one, so the pipeline was not made and SceneKit divided by its zero width. All 32 of them are accepted now, at any
  stride that keeps the components aligned. On the G15's GPU: 1 of 96 format tests right before, 96 of 96 after; SceneKit's four wrap kernels failed
  before and build now. The Memoji itself on macOS 15 has not been run: the G15 has macOS 26, which draws Memoji another way.
- **Facial expressions and hair layers in SceneKit** (#2). A compute stage-in took 16 attributes; Metal has 31, and SceneKit gives a morph's
  normals, and the relative wrap deformer's weights, the ones from 16 on. The normals were read at the wrong place, which lit a changed face
  wrong, and a mesh laid over another with relative wrapping vanished. In a SceneKit bench on the G15 the expression now
  matches its reference exactly (45,087 bytes differed before) and the layer is drawn, at most 1 of 255 from its reference.
- **GPU usage for activity monitors (issue 7).** `PerformanceStatistics` has `Device Utilization %`, `Renderer Utilization %` and
  `GPU Video Engine Utilization %`, from the GuC's engine busy time; `sysctl debug.xegfx_busy` has the raw counters. There is no separate
  tiler figure. It takes the place of a timer inherited from the NVIDIA driver, which read an NVIDIA temperature register on the Intel GPU
  four times a second. Runs on the G15; both sources agree.
- The installer leaves the version in `/Library/XeGfx-G15/VERSAO`, and a release says its own number there (`git describe` still named the one before).
- **Mapping a very large buffer no longer needs contiguous memory.** The two tables that describe the pages were asked from the kernel as
  physically contiguous blocks (57 pages for a 547 MB buffer) and could be refused when memory was fragmented. The app then got no buffer.
  Geekbench Metal met this about 45 s before both GPU resets seen on 0.1.6; that it causes the reset is not proven. With this change
  Geekbench Metal ran to the end on the G15 (one run, no GPU reset).
- **Smaller resolutions on Alder Lake-P/H and Raptor Lake-P/H are fixed** ([#6](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/6)).
  The display ran out of data while it enlarged the picture. The switch from 0.1.6, `debug.xefb_scaler_fix`, is now on by default there (7),
  confirmed by the reporter on a ROG Zephyrus M16 (`46a6`). The two pipe settings are also written again after display sleep, which has not run on that hardware.
  `debug.xefb_scaler_fix=0` or the boot-arg `xeintelfbscalerfix=0` turns it off.

- **Render passes flush only the caches they used (switch, off by default).** Every pass began and ended with
  a full flush and invalidation of all the GPU's caches, which costs little on NVIDIA and more on Intel. While a command buffer does nothing
  but passes, they now ask only for what passes need; any compute, copy or draw that may write memory still gets the full one. In a bench that
  copies WindowServer's work: full flushes 51 → 5 a frame, full invalidations 55 → 8, GPU time about 2 % lower (four runs, the switch changed
  every frame). Pictures are the same in six benches, and a control without the waits does differ. On the
  real desktop (window animations, two runs each way) it brought no gain: every average was slightly lower with it on, within the variation
  between runs. No frame was lost. xe-live bit 1048576.

## rodgod-rr 0.1.6 (Dell G15 5530, `8086:a78b`, macOS 26.7.3)

**After updating:** the shaders are compiled again, so the first start and the first use of each app can be slow. This is normal.

Tested on the G15 on 2026-12-22, with NullMoth's NVIDIA driver loaded beside it. Where something was not tested, the entry says so.

**Seven switches that make the desktop cheaper are now on by default** (the entries marked "switch" below). They were used together on the
G15 for part of one day, with no wrong picture and no lost frame, and on no other GPU. If you see black or missing parts, this turns all seven off at
once, without a restart: `echo 0 | sudo tee /Library/GPUBundles/nvmtl-xe/xe-live`. Deleting that file turns them on again. If it exists, the
number in it is used as it is; 1979736064 is all seven. The same ten benches give the same pictures with the seven on and off.

- **One unconfirmed start no longer keeps XeGfx off for good.** After a native start that was never confirmed, every later boot declined,
  and running the stages by hand counted as one more unconfirmed start. A declined boot that stays up 3 minutes now lets the next one try
  again, once, and a start by hand is not counted. The count was run through 8 sequences of boots outside the kernel; the retry itself has not
  run on a Mac yet.
- **Missing and flickering blocks in Steam and other apps that draw through OpenGL.** A buffer that a shader indexes with values read from
  memory was replaced by an empty one unless it started at a multiple of 16 bytes, NVIDIA's limit. Apple's OpenGL rebuilds the index list
  of each draw that way, so whole draws disappeared. On Intel such a buffer can now start at any byte. In Chromium 126 on OpenGL, the version
  Steam uses, a page of 32 drawings had 7 to 10 missing in every photo and now has none, and the Steam store with a video preview open while
  scrolling is clean. In a bench of 1, 2, 4, 8 and 16-byte elements, 110 of 140 buffer positions gave wrong data before, 0 now. Confirmed
  in Steam itself on the G15. The same limit kept a Memoji preview on its default shape: in a bench on the G15 eight changes of head shape
  gave eight identical pictures with the old limit and follow the change with the fix (3 of 3 runs each). Not yet confirmed on `9a49`.
- **Core ML and Vision can stay on the Intel GPU** (off by default: the file `/Library/GPUBundles/nvmtl-xe/ml-on-intel`; apps read it when
  they start). With a second GPU, Apple's `MPSGetPreferredDevice` always takes the one that is not low-power, so the models woke the NVIDIA
  GPU even when the app asked for Intel. Checked with the real function on the G15: with the switch it returns the Intel GPU, and apps still
  read it as low-power. A text page takes about 4 s there, against 1 s on the RTX 4050.
- **Vision text recognition: random wrong readings not seen again.** 26 document pages with the models really on the Intel GPU gave the same
  answer every time for each page (it was 14 bad pages in 72 in 0.1.0). One page still reads 47 of 69 words, 51 on the RTX.
- **Installer: Apple kexts outside `/Library/Extensions` stay in the auxiliary collection** (issue 5, `com.apple.nke.rvi`). Every kext of the
  collection in use that lives elsewhere is now passed to `kmutil` by path. Checked by building collections on the G15; not on a machine
  that has that kext. The installer also keeps the `xe-live` switches when it updates.
- **The display driver no longer stays off for good after two short starts** (issue #3). Two starts in a row that ended before 2 minutes kept
  XeGfxIntelFB off until NVRAM was cleared by hand, and XeGfx then counted a failed start of its own. Now a boot with it off that stays
  up 2 minutes (3 for XeGfx's own count) allows one more try at the next boot; a failed try keeps it off. The counting was tested outside the
  kernel (`g15/teste_guarda.cpp`); the recovery has not been run on a Mac.
- **Test switch for smaller resolutions on Alder Lake-P/H** (issue #6), off by default and not run on that hardware: `debug.xefb_scaler_fix`
  (or the boot-arg `xeintelfbscalerfix=<n>`) makes, while the picture is enlarged, up to three settings that Linux makes there: 1 underrun
  recovery off, 2 programmed pipe slots, 4 plane slots; 7 is all. Each change of size now also records in `XeFBUnderrun` whether the
  display ran out of data in the new size.
- **Chromium browsers (Brave, Chrome 159) fell back to software rendering** when the Intel GPU is the only one (issue #3): ANV made a
  temporary file for its state table, and the browser's GPU sandbox refuses that file, so no Vulkan device came up. The table
  now lives in reserved memory. Checked on the G15 with Chrome 159, sandbox on: compositing, WebGL, WebGPU and video
  are accelerated on the Intel GPU. On this laptop with two GPUs, Chrome used to land on the NVIDIA GPU for the same reason; it now
  takes the Intel one by itself.
- **`XeGfxWebKit.kext` is injected again** (issue #3). The kext in 0.1.4 and 0.1.5 asked for `___cxa_atexit`, which neither the kernel nor
  Lilu has, so OpenCore refused it with `Invalid Parameter`, whatever its version; the one in 0.1.3 did not. The build now
  forbids that symbol and stops if any symbol cannot be found. Not booted yet.
- **Apps that convert video through VideoToolbox could hang on first use** (issue #3, Discord at about 400 % CPU). VideoToolbox's conversion shader takes
  seconds to translate, and every thread that needed it translated it again by itself. Now one thread translates and the others wait for
  the result, and the translator renders its substitution list once per function, not once per block. In a bench with an
  empty cache and four threads: 86 to 26 s of CPU, 23 to 16 s until the picture is ready. The shaders and the pictures are identical. The first
  use still takes seconds; later ones come from the cache. Reproduced with VideoToolbox, not in Discord itself.
- **Freezes when memory is nearly full:** the driver no longer searches for contiguous memory inside a frame when its store of ready
  pages runs out, and refills the store earlier. On by default; no freeze since on the G15 in a morning of normal
  use (2026-12-22); a long session with little free memory was not forced. `-xegfxnovmguard` or `debug.xegfx_vm_guard=0` turns it off; `-xegfxvmguard` also sizes the
  store by the memory (64 to 256 MB). `debug.xegfx_pages` now also counts what was allocated outside the store (`chunk_direct`, `page_single`).
- **Less GPU work in WindowServer when a window leaves full screen** (three switches; the first two on by default), bits in
  `/Library/GPUBundles/nvmtl-xe/xe-live`, read again every 250 ms. In a bench they give the same pixels in every test scene.
  On the G15, with three windows behind, leaving full screen went from 32 to 44 frames/s with the first two on (median of 6 each; longest
  gap 75 to 42 ms). The third added no clear gain there. Longer use has not been tested.
  - `33554432`: a pass that clears a linear surface draws into a tiled image, copied into the surface at the end. A 1339x851 window with
    8 blended layers went from 7.2 to 3.0 ms.
  - `67108864`: a pass that samples its own target reads it behind a barrier, instead of a copy of the whole target. Those copies were 1.7 ms
    of the 12.6 ms a request took while leaving full screen.
  - `134217728`: a pass that clears a texture larger than its area clears only the part drawn since the last whole clear in the same command
    buffer. In a bench the wait before such a pass went from 0.39 to 0.01 ms.
- **Half-precision constants in render shaders are read together** (switch, on by default in WindowServer: `NVMTL_SAFE_ALIGN4=1` for one process, or bit `268435456` of `xe-live` for
  WindowServer). The alignment guard told the compiler such data was only 2-byte aligned, so each 16-bit value was a memory read of its own
  for every pixel. In a bench, with the same pixels, QuartzCore's video colour conversion went from 3.4 to 2.3 ms for 917x516 with a Display P3
  target, and from about 2.1 to 1.8 ms with an sRGB one. In WindowServer, which runs the second kind here, the pass only went from 3.03 to
  2.93 ms, too little to tell from the run-to-run spread.
- **Shorter object lists** (switch, on by default: `xe-live` bit 536870912 for WindowServer, `NVMTL_SHARE_MEM=1` for one process). Each
  submission lists every memory the process has allocated, and the kernel spends about 2.5 us on each. Small images and private
  buffers can now share 32 MB blocks, so nothing is left out of the list. In a bench with 150 textures: 68 to 28 objects a submission,
  half the kernel time, same images. In WindowServer it does not help (133-190 objects a submission with it, 194 before): its list is
  about 290 separate memories, buffers and imported surfaces, which it does not merge. It does help there together with the next entry. The pass profile now prints what the list is made of.
- **Each submission lists only the memory it uses** (switch, on by default: `xe-live` bit 1073741824 for WindowServer, `NVMTL_USE_LIST=1` for one
  process), as Apple's Intel driver does. Metal says which resources a command buffer uses; the plugin now passes that to ANV
  (`mesa-submit-list.patch`). Heaps, residency sets, acceleration structures and indirect command buffers still list everything.
  In a bench with 150 surfaces and 150 buffers: 165 to 33 objects a submission, 190 to 84 us in the kernel, no wrong colour in 9000
  reads. Bit 2147483648 (or `NVMTL_USE_LIST=2`) only checks: it lists everything and logs what the short list would have missed.
  In WindowServer on the G15, with a video playing: the check found nothing missing in 5085 lists; then, two 9 s runs each, the kernel
  time per submission went from 402 to 275 us with it, and to 179 us with the shared blocks as well (180, 82 and 64 objects), no frame lost.
  The CPU use of WindowServer varied too much between runs to compare. Longer use has not been tested.
- **Colour compression (CCS) for 8, 16 and 32-bit images** (switch, on by default: `xe-live` bit 16384 for every process, images made from then on;
  `NVMTL_CCS=1` for one process). The plugin made every image viewable in any format, and ANV then leaves it uncompressed; it now names the
  formats. Images with shader write usage and heap images stay uncompressed. On the G15, same pixels in every bench: drawing a 4K R8 mask
  3.2 to 1.8 ms, scaling 4K down to 1080p 1.07 to 0.90 ms, most other scenes within 4 %, and one window-sized blended pass slower
  (0.23 to 0.27 ms). It is on in WindowServer and in apps on the G15
  since 2026-12-22, with no lost frame in the first 23 minutes; it was measured there only together with the next entry.
- **Window layers that a later opaque layer covers are not drawn** (switch, on by default: `xe-live` bit 8192 for WindowServer, `NVMTL_COVERED=1` for one
  process). While a window is animated over a playing video, WindowServer paints the whole window again for each video frame; for Safari, five
  window-sized layers lie under an opaque sixth. Large rectangles are recorded as indirect draws and the covered ones get an instance count of 0
  right before the submission, once the vertices are final. On the bench, that window went from 2.16 to 0.92 ms of GPU time; 600 random scenes gave the
  same pixels, and a deliberately wrong rule was caught in 201 of them. In WindowServer it works, but
  skipped only 4097 of 117572 large layers in the first 17 minutes; with it and colour
  compression on, leaving full screen over a playing video went from 44 to 54 frames/s (median of 12 each, same boot, alternating order).
  Entering full screen and the window animations did not clearly change.
- **Cheaper locks in the kernel**: finding the current thread, done on every lock, walked a chain of slots that grew with the number of
  threads (7 to 150 steps in a model of it); now 1 or 2. `debug.xegfx_threads` shows it. Not measured on a running system yet.
- **Decoded video goes straight into the client's surface** (off by default: the file `/Library/GPUBundles/nvmtl-xe/video-direct`, or
  `XEVIDEO_DIRECT=1`). The GPU copied each picture into a buffer and the CPU copied it again. CPU time per picture in a bench: AV1 1440p
  1.35 to 0.77 ms, H.264 1080p 0.89 to 0.63, HEVC 1080p 0.93 to 0.67, with the same bytes in 690 pictures. The VP9 decoder has the same
  change but was not compared. Not run in Safari yet. **Keep it off for now**: in one of the bench runs with it on, the GPU stalled for
  about 1 s and the screen lost a frame; the cause is not known. It did not happen again in 10 alternating runs or in
  118 decoder starts, three at a time, with the screen scrolling.
- **GPU time per render pass** (a diagnostic, does nothing unless asked): the request file can now name one process, a number of passes
  and `pixels`; each line also gives the draws, the shaded pixels, whether the target is loaded or cleared, and whether it is linear.

## rodgod-rr 0.1.5 (Dell G15 5530, `8086:a78b`, macOS 26.7.3)

**After updating:** the shaders are compiled again, so the first start and the first use of each app can be slow. This is normal.

Tested on the G15 on 2026-12-21, with NullMoth's NVIDIA driver loaded beside it. Where something was not tested, the entry says so.

New:
- **H.264 and HEVC (8 and 10 bit) encoding** on the Intel video engine, as VideoToolbox encoders, through Vulkan Video in ANV.
  60 frames of 720p came back from our decoder at 54.5 dB (H.264), 60.7 dB (HEVC) and 57.2 dB (HEVC 10 bit), at 5 to 9 ms a
  frame. `xegfxvideo=0` turns it off together with the decoders; `XEVT_NO_H264ENC=1` or `XEVT_NO_HEVCENC=1` in a process, one.
- **Colour profile, Night Shift and gamma on the display engine** instead of the GPU, on displays 12 and 13 (Tiger to Raptor
  Lake). Tested on Raptor Lake-S only, Night Shift and display sleep included. In one run of each, WindowServer used 15 %
  less CPU per frame and sent about half the command buffers. `xegfxagdc_fbcapex=0` turns it off. Meteor and Arrow Lake
  keep it on the GPU: their linearization table is different.
- **HiDPI modes, off by default** (`xeintelfbhidpi=1`): desktops of 2560x1440 up to 3840x2160 that the display engine shrinks
  to the panel, so a 1080p panel can look like 1280x720 up to 1920x1080 at 2x. Tested up to 4K at 120 Hz, display sleep
  included. The picture is sharper, but drawing that many pixels is heavy for a 16 EU GPU. The display clock goes up only in
  these modes. Tiger Lake and Alder/Raptor Lake-S only.

Laptops other than the G15:
- **Screen stuck at the Apple logo with only the cursor moving** (issue #1): when the EDID has no detailed timing close to the measured
  rate, the timing now comes from the display hardware. Without one macOS never sent a frame. Confirmed on an Alder Lake
  laptop (`46a8`) and on a Tiger Lake one (`9a49`, issue #2). `-xeintelfbnopipetiming` turns it off.
- **Firmware for every family** is in the kext: ADL-P/RPL-P, MTL/ARL and TGL/RKL (GuC 70.1.1, the version i915 asks for there)
  beside the one ADL-S and RPL-S use. The HuC also answers to the name Tiger and Rocket Lake ask for. No rebuild needed.
  Only the ADL-S/RPL-S one was tested with this build.
- Refresh rate label (issue #1: 58 Hz on a 60 Hz panel): the boot measurement could end between two frames, and an EDID
  timing with the totals the transcoder runs is now accepted up to 5 % from the measured rate. One with other totals
  gives only the rate.
- DisplayID timings (type I and VII) are read as well, the panel size in mm comes from the detailed timing, and the hardware
  cursor is claimed even when the plane is only free later (ideas from WTLIntelGfx PRs #38, #41 and #25).

Fixed:
- Boot stopped at the logo, rarely: arming the display pipe took the accelerator's lock before the framebuffer controller's
  gate, and WindowServer's `open()` the other way round. The gate now comes first.
- Boot counter: with the panel on the discrete GPU (iGPU as display-other, `0380`) XeGfx declines before counting a start, and a
  start whose stages end in an error is uncounted after three more minutes of uptime. Either one used to make the next
  boot on the Intel panel come up without Metal. A hang or a panic is still counted. `instalar.sh` warns when the counter
  would keep the next boot without Metal, and shows how to clear it.
- Cursor: a cursor changing size (shake to locate) showed parts of old images (issue #1). Every image is now 256x256, goes
  to the half of the memory that is not on screen and is flushed from the CPU cache before it is shown.
- The boot logo no longer shows for a moment when the refresh rate changes: the firmware's surface is cleared first.
  The progress bar jumping back to half before the desktop is gone on the G15 too, probably for the same reason.
- Camera RAW photos (Sony ARW and others) crashed Preview: the Metal plugin gave Core Image's RAW kernels their neighbours'
  parameter types. The translator also learned `llvm.copysign`, which the sharpening kernel uses. A 60 MP ARW now matches the
  CPU's picture at 56 dB.
- WebGL terminals (Claude and other Electron apps with xterm.js): the window went grey and the terminal white, because the
  translator refused a shader with 16 textures in a local array.
- Animated Memoji: compute stage-in accepts `half3` and `half`. VFX's three blend kernels failed to build, which crashed
  `SecurityAgent` and `loginwindow` on the `46a8` laptop (issue #1). The kernels build now; not confirmed there yet. An app denied in
  `nvmtl-xe-allow.txt` for this can be allowed again.
- Discord 2.0 (`path_tile_vertex`, issue #1): a `float2` read of a local struct of two ints. Tested on an equivalent shader, not in
  Discord itself.

Switches to measure, both off:
- `debug.xeaccel_boost=1` raises the GPU's minimum clock while WindowServer's composites are late (4 ms or more) and lowers it
  200 ms after the last one. On the G15 it made no clear difference in frames per second.
- `xegfxagdc_bgra=1` (boot-arg) tells CoreDisplay that the plane shows BGRA. Measured on the G15: no gain.

Building:
- `g15/compilar/fontes.sh` fetches everything by itself, firmware included.
- `g15/compilar/ferramentas.sh` builds the tools Mesa needs (LLVM, mesa_clc, meson) without Homebrew.
- `g15/modos.swift` lists the display modes and tries a HiDPI one that reverts by itself.

## rodgod-rr 0.1.4 (Dell G15 5530, `8086:a78b`, macOS 26.7.3)

**After updating:** the shaders are compiled again, so the first start and the first use of each app can be slow. This is normal.

Booted on the G15 on 2026-12-21, with NullMoth's NVIDIA driver loaded beside it: the stage 1 self test entered 9 of 9
pages, WindowServer's mipmapped views got their stand-ins (no mipmap refusals left), and no GPU hang.

Video decoding on the Intel GPU, now also HEVC and AV1:
- HEVC (Main and Main 10) is decoded on the Intel video engine through Vulkan Video in ANV (`VK_KHR_video_decode_h265`).
  VideoToolbox gets it as `hvc1` and `hev1`. The output matches Apple's software decoder frame by frame, and 7 JCT-VC
  conformance streams (TILES, SLIST, LTRPSPS) by the MD5 of the whole file. `XEVT_NO_HEVC=1` in a process turns it off.
- AV1 (Main profile, 8 and 10 bit) is decoded the same way (`VK_KHR_video_decode_av1`), as `av01` in VideoToolbox. It
  matches the libaom test vectors bit for bit (sizes, temporal and spatial layers), except film grain: ANV applies the
  grain only from Xe2 on, so those videos play without it. A video with spatial layers shows one frame per temporal unit.
- Mesa patch `mesa-av1-reference-scaling.patch`: each AV1 reference keeps its own size, so a reference of another size is
  scaled (spatial layers, resolution changes without a key frame). Motion field projection also needs the same height.
- HDR10 metadata (mastering display and content light level) is attached to the pictures of every codec.
- The Vulkan Video session code is shared by HEVC and AV1. It reserved at most 32 memory blocks per session; an AV1
  session needs more, which failed the first decode. It now takes up to 64 and frees them all when the session closes.
- Booted: QuickTime Player plays HEVC 1080p and AV1 2560x1440, Safari plays a local HEVC `.mov`, and YouTube AV1 1080p
  in Safari dropped 0 of 10266 frames. YouTube offers AV1 only for part of its videos; the others stay on VP9.

From the upstream issues (watchthelight-labs/WTLIntelGfx):
- #26: a kernel mapping of several physical ranges had only the first page of each range entered by IOKit. A first
  touch of another page with a spinlock held could not fault it in and panicked. Every page is now entered right after
  the mapping (`wireRange` and unwire), in `xg_vm_map_ranges` and `xg_vm_x_map_at`. The stage 1 self test maps 3+1+5
  pages and checks all nine.
- #31: read-only mipmapped 2D views of a buffer (WindowServer's icons and blur) were refused, and the caller took its
  slow path. They now get a stand-in refreshed at every submission, showing level 0. `NVMTL_NO_MIP_STANDIN=1` goes back.

## rodgod-rr 0.1.3 (Dell G15 5530, `8086:a78b`, macOS 26.7.3)

**After updating:** the shaders are compiled again, so the first start and the first use of each app can be slow. This is normal.

Booted on the G15 on 2026-12-18 and 19, with NullMoth's NVIDIA driver loaded beside it. Problems still open are in the
[known issues](KNOWN-ISSUES.md).

Video decoding on the Intel GPU:
- H.264 and VP9 (profiles 0 and 2) are decoded on the Intel video engine through Vulkan Video in ANV. The output matches
  Apple's software decoder (H.264) and 14 libvpx test vectors (VP9) bit for bit. Mesa is built with the video codecs.
- `libnmxvt.dylib` registers the decoder with VideoToolbox in every process, including `VTDecoderXPCService` and
  sandboxed Apple apps. It ranks 1200, above NullMoth's NVIDIA decoders, so a video does not wake the NVIDIA GPU.
  `xegfxvideo=0` at boot (or `NMXVT=0` in a process) turns it off.
- The accelerator publishes `IOGVAXDecode`, so VideoToolbox reports a VP9 hardware decoder from the moment a process
  starts. Safari asks this once, early, and offers VP9 only when the answer is yes. `-xegfxnovp9` turns it off.
- Booted: QuickTime Player plays H.264 on the Intel GPU, and YouTube in Safari plays VP9 at 3840x2160 and 60 frames per second.

Sandboxed apps (QuickTime Player, Safari's GPU process):
- A sandbox that denies `/dev/dri` gets its render node through an IOKit user client (`XGDR`). libdrm reports the PCI
  information and finds the nodes even when listing the folder is denied.
- Where the sandbox denies `pipe()` or `kqueue()`, libdrm uses a local socket in their place.
- The accelerator's state (`IOGVAXeGfxArmed`, `IOGVAXeGfxDual`) is published in the registry, for processes that may not read sysctls.
- XeGfxWebKit, an optional Lilu plugin loaded by OpenCore, lets Safari's GPU process map the Metal plugin and its
  libraries. Its sandbox otherwise refuses the executable mapping. It is a port of WhateverXe's hook (b00t0x, BSD-3) and
  admits only our files, and only in `com.apple.WebKit.GPU`. `-xegfxwebkitoff` turns it off.
- Shader caches work under those sandboxes. The translator's AIR and SPIR-V caches are written without `fsync`, which the
  sandbox denies. Mesa's disk cache stays on even when `getegid` is denied. Opening a YouTube video the second time took
  ~42% of one core in Safari's GPU process, down from ~235%.

Display:
- Composited frames are scanned out directly: the panel's plane points to WindowServer's surface, instead of the kernel
  copying each frame word by word. Booted with 2123 frames and no fallback, and YouTube 4K60 in Safari now drops frames
  only while the video opens (before: ~1000 of 15000). `-xegfxnoflip` or `debug.xeaccel_iop_xe_flip=0` goes back to the copy.

Window animations:
- Maximizing and restoring windows no longer stutters. The first time the GPU used a memory object, its pages were
  allocated one 4 KB page at a time inside the frame, so a 16 MB buffer took ~4000 allocations. Pages now come in 64 KB
  chunks, from a reserve that a background thread keeps zeroed (64 MB). The page cost is 0.6 µs instead of 6.6, and the
  slowest frames went from 70-386 ms of page work per half second to 49 ms at most. `-xegfxnochunk` turns it off. The
  sysctls are `debug.xegfx_vm_chunk`, `debug.xegfx_vm_pool` and `debug.xegfx_pages` (cost by object kind).
- Userptr objects take their pages with one lookup per contiguous segment instead of one per page.

Diagnostics (all off by default):
- `debug.xeaccel_drm_calls`: DRM calls per kind, with kernel time, and WindowServer counted separately.
- Plugin CPU profile (bit 4194304 in `/Library/GPUBundles/nvmtl-xe/xe-live`, or `NVMTL_PROF=1`): time per call kind and
  per draw step, and a `prof gpu` line with each command buffer's GPU timeline (submit to start, run, end to wake, GPU idle before it).
- Descriptor sets for binding tables can be recycled across command buffers (bit 16777216 in `xe-live`). In daily use on
  the G15, not on by default yet.
- `g15/anim-quadro.sh`, `g15/anim-gpu.sh`, `g15/anim-eb.sh`, `g15/prof-ws.sh`: frame time during window animations.

## rodgod-rr 0.1.2 (Dell G15 5530, `8086:a78b`, macOS 26.7.3)

**After updating:** the shaders are compiled again, so the first start and the first use of each app can be slow. This is normal.

Dual GPU: XeGfx runs beside NullMoth's NVIDIA driver, as on Windows. Booted on the G15 on 2026-12-18 with both loaded:
the Intel GPU composites, a window drawn by the RTX shows on the Intel panel, the RTX sleeps in GC6, and sleep and wake work.

- The boot with NullMoth hung at 45 %: both accelerators registered `debug.nvaccelfb`. Ours is now `debug.xeaccelfb`, and
  the other shared sysctls are `debug.xeaccel_*`.
- Apps saw only the Intel GPU: both plugins named their device class `NVMTLDevice`. Ours is `XeMTLDevice`.
- The Intel device reports `isLowPower` when another GPU is present, as on Apple's dual-GPU Macs, so the Intel GPU stays
  the default. Switch: boot-arg `xegfxdual` (absent = automatic, 0 = off, 1 = on), `debug.xeaccel_dual`. The switch itself is built, not yet run.
- Chromium (Electron apps) and CoreML/Vision still pick the NVIDIA GPU and keep it awake; on the G15 they are denied in
  NullMoth's `nvmtl-allow.txt` (`-Name` lines before `*`). Cause not found yet.

## rodgod-rr 0.1.1 (Dell G15 5530, `8086:a78b`, macOS 26.7.3)

**After updating:** the shaders are compiled again, so the first start and the first use of each app can be slow. This is normal.

Booted on the G15 (2026-12-17 and 18). With the screen lit and still the package reaches PC10 (it stayed in PC2), and
sleep from the menu ends at the lock screen.

- Screen power and sleep, off by default: `xeintelfbpower=<bits>` at boot or `debug.xefb_power` (root) at once; the G15
  boots with 20505. Watermarks, DMC firmware, display wells, PSR1, DC5/DC6 as in i915; panel, port and PLL off while the
  display sleeps, with retraining at wake; DC9 during system sleep. `debug.xefb_power_info` and `-xefbsleep` show what
  each setting did.
- Laptops with an NVIDIA GPU left without a driver: set `AAPL,iokit-ignore-ndrv` on it (INSTALL). Otherwise Apple's
  generic framebuffer takes it, and each sleep waits 30 s and skips the lock screen.

Changes since 0.1.0 (plugin on NullMoth 3.4.1, GPU priorities, cursor, Intel panel and Vision fixes), booted on the G15 from 2026-12-16:

- Fixed a rare panic, seen once, 66 s after a boot: "thread_invoke: preemption_level 1" in WindowServer, `idr_preload` under
  `drm_syncobj_get_handle`. LinuxKPI's `idr_preload` allocated with the thread pinned, which on XNU means preemption off, so
  an allocation that had to wait for memory stopped the machine. Every new syncobj and GEM handle goes through it. Built, not run.
- A command buffer that draws in an IOSurface or a drawable reports "scheduled" only once the GPU has finished it, in every app
  on Intel (it was so only for Chrome, Chromium and Edge). Unity presents its drawable from the scheduled handler and
  Electron can hand its layers over the same way; "scheduled" came 0.3 ms after the commit of a 770 ms frame, and the
  surface still showed an earlier frame. Measured with a test program, before and after;
  Novabench 3D no longer steps back (seen by the user).
  Bit 1048576 in `xe-live`: off.
- Hardware cursor: an image up to 128x128 goes to the next of four slots instead of over the one on screen, so the wait
  cursor no longer mixes two of its images (booted). Larger cursors are unchanged.
- `debug.nvaccel_iop_clk`: reads a test clock from each frame copied to the Intel panel (surface before and after the copy,
  and the panel), to find which step brings an old picture back. Off by default.
- GPU priorities, as in Apple's driver: the plugin takes the priority an app or WindowServer gives a
  command queue (`setGPUPriority:`, 0 1 2 4 5) and turns it into the same GuC bands as Apple's Intel driver (0, 2, 3, 1,
  0). Before, every request was refused and all work ran in one band. One Vulkan queue per process is kept: the i915
  context priority changes with the command buffer being submitted. Needs the new XeGfx kext (any process may raise its
  context, as on macOS; the highest user priority is the GuC's band 0) and the new Mesa; with older ones it stays in the
  default band. Bit 262144 in `xe-live` turns it off.
- A request that waits too long goes up a band: the GuC's bands are strict, and with the first build
  of the priorities a request in the last one waited 10 to 18 s while an app kept the GPU busy. 200 ms from band 3 to 2,
  2 s from 2 to 1, never to 0.
- Compute shaders whose groupshared counter is a one-element array (`groupshared int c[1]`, common in Unity) are translated
  (booted): six shaders of Novabench 3D were refused with "atomic i32 pointer targets Array" and skipped, which left part of the scene black.
- The GPU can switch to another process between the render passes of a frame (gfx 12.0). Mesa turns 3D preemption off on
  this generation, so WindowServer waited for the whole frame of an app whatever its priority. With a 170 ms frame of 60
  passes, a short job waits 4 to 5 ms instead of 159 ms; the app takes 230 ms instead of 175, because the rest of the
  screen now gets its share. A frame with one long pass or draw is still not interrupted. Measured on
  the panel with such an app: 117 compositions per second with both, 75 without the priorities, 12 without the switch
  points, 6 without either. Bit 524288 in `xe-live`: off.
- The plugin and the translator are now based on NullMoth 3.4.1 (they were on 2.6.2). Everything this driver adds for
  Intel is kept: surfaces drawn in their own pages, the copy taken for a target that samples itself, the barriers ANV
  needs, the recent descriptor sets, full-screen video on the Metal path.
- The recent descriptor sets skip pipelines with a GL uniform layout, new in 3.4.1: those sets hold one more descriptor.
- The plugin's Objective-C classes have names of their own (`tools/gera_nomes_xe.sh`), so it and NullMoth's NVIDIA plugin
  can live in one process. `NVMTLDevice` keeps its name until the accelerator kext asks for the new one.
- The plugin only ever treats the `NMXAccel` accelerator as its own, even with an NVIDIA accelerator beside it.
- Vision text recognition: no wrong reading in 48 on the short test, where 0.1.0's plugin had 6 in the same boot.
  Pixel-coordinate linear samples use the exact blend, not the hardware filter (`NVMTL_PIXEL_HW_FILTER=1` turns it on).
- Window and screen captures made by WindowServer were read before the GPU had drawn them (black or cut). WindowServer
  now waits for the surfaces it draws, except the panel's own (booted: 32 of 32 captures complete, 5-7 of 32 before).
- Intel panel: a frame the GPU had not finished within 100 ms was copied to the panel anyway, showing an older picture
  under heavy GPU load. The copy now waits up to 1 s, then keeps the current picture.
- Intel panel: WindowServer drew into a surface still queued for the panel (the queue takes four frames, it has three
  surfaces), so a newer frame was shown before an older one. It now waits for the surface to leave the queue
  (booted; the wait has not been seen acting yet).
- Shader libraries the in-process reader refuses now go to `nvmtl-air-dis`, packed beside the plugin.

## rodgod-rr 0.1.0 (Dell G15 5530, `8086:a78b`, macOS 26.7.3)

**After installing:** the shaders are compiled, so the first start and the first use of each app can be slow. This is normal.

First release of this repository, on top of gupaixao's G15 port and WTLIntelGfx `137618a`. Below this section the
history is WTLIntelGfx's. Kexts: XeGfx 0.0.48, XeGfxAccel 0.9, XeGfxAGDC 0.1.1, XeGfxIntelFB 0.15.

- Runs beside the daily drivers: the kexts match only the fake device ID of a separate test EFI.
- Brightness on any panel: AppleBacklight gives up on panels outside Apple's table, so the kext adds a curve itself. The
  lowest step no longer switches the screen off: it is 13/255. The kext should take the minimum from the machine's VBT, as
  i915 does, but could not read that table on the G15, so it used its built-in 13/255, which is also what the G15's table
  says. `XeFBBrightnessMin` in the I/O registry shows "firmware table -1" when this happens.
- Refresh rates within the EDID's range (120, 90, 60 and 48 Hz here) and smaller resolutions through the pipe scaler.
- Full screen video no longer takes WindowServer down: the layer stays on the Metal path.
- Faster start: shader translation folds the QuartzCore constants (NullMoth `ce9fe2a`), one surface mark per commit
  (NullMoth `b7e8013`), higher WindowServer queue priority (GeekAudio).
- `tools/report.sh` and issue forms for reports from other machines.
- Known: Vision text recognition is sometimes wrong; no hardware video; sleep is not tested.

## Unreleased (plugin, booted: N-384, 2026-11-26)

- Metal plugin: a texture barrier now refreshes the self-read snapshot. The finding is jxy333967's
  (samwu07/xegfx-thinkbook14plus-mtl issue 2), and a tester's rendering faults on a Core Ultra 5 225H went away with
  the same change. Writing 8192 to `/Library/GPUBundles/nvmtl/xe-live` turns it off for an A/B test. The test laptop
  showed no such fault before, and shows none with it: this boot proves only that it does no harm here.
- First WindowServer run on macOS 26.7.3 beta 25G416, with XeGfx 0.0.48, XeGfxAccel 0.9, XeGfxAGDC 0.1.1 and
  XeGfxIntelFB 0.10: stages 1 to 7, the Vulkan and Metal probes, then 300 s with WindowServer on the Intel GPU
  (12 accelerator clients). The plugin ran against the shader translator of NullMoth's 2.9 package.
- What the accelerated desktop is worth on this laptop at idle, 150 s each within the same half hour: composited in
  software the package averaged 93.5 C at 50.6 W with WindowServer at 70 to 220 % CPU; accelerated it averaged
  56.4 C at 17.0 W with WindowServer near 2 %. The laptop's cooler is weak, so the temperatures are high for this
  model; the power figures carry over better.

## XeGfxIntelFB 0.10 (booted: N-383, 2026-11-26)

XeGfx.kext itself is unchanged (0.0.48). This is the framebuffer kext for the built-in panel.

- The hardware cursor works with the firmware framebuffer at any GGTT base. 0.9 only took a framebuffer at
  `0xFF000000`, where the Legion's firmware puts it. 0.10 reads the base, stride and height of plane 1A, works out
  where the framebuffer ends and keeps the cursor's 64 pages above it; a framebuffer that reaches past `0xFFFA0000`,
  a tiled plane or a busy cursor plane still turns the hardware cursor off. The kernel log says which:
  `XeGfxIntelFB: hw cursor ready: 256x256 ARGB at GGTT fffa0000, firmware framebuffer ff000000-fffa0000`, or a
  "hw cursor off" line with the register values. Tested only on the Legion, where the base is the old fixed one;
  other bases are checked by reading the code, not on hardware.
- Boot guard fix. Every start of the kext counts in the NVRAM variable `xeintelfb-starts` and clears it 120 s later;
  two counted starts turn the kext off so a hanging panel driver cannot loop. Only the first clear of a boot ran, so
  a second start in the same boot stayed counted, and with one more leftover the kext stayed off for good while the
  panel ran on Apple's IONDRVFramebuffer without anything on screen saying so. Each start now arms its own clear.
  If the panel is on IONDRVFramebuffer and `nvram 7C436110-AB2A-4BBB-A880-FE41995C9F82:xeintelfb-starts` reads 2,
  delete the variable and restart.
- 0.9 (2026-10-31, not listed here before): hardware cursor on pipe A's cursor plane, 256x256 ARGB.
- Release `xeintelfb-0.10`: the kext with `install.sh` and `uninstall.sh` (they rebuild the auxiliary kernel
  collection; run them only with XeGfx not loaded).

## 0.0.48 (booted: N-372)

- Stage 4 moves the boot framebuffer out of the GuC area before i915 starts (WTLIntelGfx issue #13). When the GOP's
  GGTT mapping crosses `0xFEE00000`, its entries are copied to a free range below it and PLANE_SURF follows at the
  next vblank; a surface that ends below the top (including one at GGTT 0), or starts at or above it, is left alone. A
  reclaimed target is kept clear of every enabled plane and cursor. If the move is refused and the framebuffer still
  crosses the top, stage 4 stops before i915 starts, so the GuC image is not drawn over the panel. Replaces the
  separate XgFbMove kext for stages run by XeGfx.
  Written and tested by samwu07 on a ThinkBook whose framebuffer crosses the top (PR #16). On the Legion the boot
  surface sits at `0xFF000000`, so N-372 took the "not needed" path: status 0, stages 1 to 7 and the userland checks
  pass. The result is in the kernel log line "stage 4 boot framebuffer move" and in the GPU's `xegfx-fbmove` property.
- First run on macOS 26.7.3 beta (25G416): loads and passes stages 1 to 7 unchanged.
- `tools/link.sh` takes `NO_LINKCHECK=1` to skip the checks that read the kernel collections.
- Tester result (samwu07, ThinkBook 14+ 155H `7D55`, macOS 15.8.1 24H32, the released zip): stage 4 move status 1,
  `0xfe800000` to `0x80000000`, stages reach 7, desktop up
  ([report](https://github.com/watchthelight-labs/WTLIntelGfx/pull/16#issuecomment-6847114272)). The Legion (`7D67`) takes the not-needed path.

## 0.0.47 (booted: N-355)

- The stage 2 probe and the later stages find an Intel GPU whose PCI class is 0380 (display, other) as well as 0300. A MUX in discrete mode leaves the iGPU as 0380, so the probe found nothing on those machines (I-125, reported by two testers).
- Stage 4 no longer panics on GPUs older than Meteor Lake. i915 looks up the PCH's ISA bridge there, LinuxKPI names a kobject after that driverless device, whose name is NULL, and `xg_vsnprintf` read the NULL format string. It now prints "(fmt null)" as FreeBSD's kvprintf does (I-124, Alder Lake-P tester report in #3). Meteor Lake and Arrow Lake skip that lookup, which is why our machines never hit it.

## Unreleased (plugin, booted: N-319, N-320)

- Horizontal bands across the desktop while typing or scrolling are gone (I-119). An app's render pass or IOSurface write
  on ANV could still be running when WindowServer composited the surface, so a half-drawn frame reached the screen.
  On Intel, every process except WindowServer now waits at commit for command buffers that render or write an IOSurface.
  Writing 64 to `/Library/GPUBundles/nvmtl/xe-live` turns this off live for A/B tests. N-320: no bands with it on,
  bands within seconds with it off. mtlbench under load stays at 4.6 to 5.0 ms per frame.
- WindowServer waiting for its own command buffers (N-318) and a GPU barrier at the start of each command buffer
  (N-317) did not help; the barrier is still in, `NVMTL_XE_CB_BARRIER=0` turns it off.

## 0.0.46 (booted: N-300 to N-302)

- A userptr page that is being freed is never wired again (I-121). `vm_page_unwire` dropped the last wiring before `vm_page_free` took the run out of the table, so a new hold on the same page could take the count from 0 to 1 in between and `vm_page_free` panicked with "freeing wired page". It happened at the restart that ended N-299 after 5.6 hours under load. The restart that ended N-300, with the desktop live under the same load, did not panic.

The NvGfx `xe` side of the same runs:

- XeGfxIntelFB 0.6 publishes `VRAM,totalMB` on the GPU (3/4 of RAM above 4 GB, the size ANV gives its heap), so System Information shows "VRAM (Dynamic, Max): 24576 MB" on a 32 GB machine instead of the 15 MB firmware framebuffer (N-301). `xeintelfbvram=<MB>` overrides it.
- XeGfxIntelFB 0.7 reads the panel's EDID over eDP AUX A and measures the refresh rate from the pipe's frame counter. The panel gets its real name, size and 165 Hz, macOS applies the same display override it uses on the NVIDIA GPU, and the HiDPI 1280x800 mode is offered (N-302). Scaled sizes larger than half the panel still need the pipe scaler, which is not done yet.
- XeGfxIntelFB 0.8 names the GPU by generation ("Intel Arrow Lake Xe-LPG" for 7D67), and the Metal device on Intel uses the same name (built, not booted).
- Plugin: `NVMTL_XE_UNIFIED=1` in nvrm610.conf makes the Intel device report unified memory. Off by default; N-302 runs WindowServer with it on.
- Plugin: heap textures keep their swizzle and buffers record their memory type, which fixed the flat yellow Dock symbols (I-120). N-298 ran four hours of desktop under load with it.

## 0.0.45 (booted: N-295, N-296)

N-295 (`gtawake=2`) froze 16 minutes into the Intel desktop with the same rendezvous panic, so forcewake is not the I-116 cause. N-296 ran the same build with `xegfx.nvram_trace=0` and the Intel desktop stayed up for the full hour. The trace's NVRAM writes run in SMM on this firmware, where a CPU cannot answer the rendezvous interrupt, so the trace is now the main suspect. Leave it off for desktop runs.


- `xegfx.gtawake=1` holds every GT's wakeref, `=2` also takes forcewake on all domains, so the GT never enters RC6. Off by default. It mirrors what stopped the whole-Mac freezes on another Xe port (I-116). The implementation of `xg_i915_gtawake` is in the NvGfx fork's `gpu/xkpi` overlay.
- `XeGfxGt` in the registry reports `gtawake-gts`.

## 0.0.44 (built, not booted)

- `xegfx.irqoff_check=0` turns off the interrupts-off checker and its 20 ms wakeup, to A/B it against the I-116 freeze. The checker stays on by default.

## 0.0.43 (booted: N-290)

- The interrupts-off watchdog names the CPU and the caller before macOS hits its rendezvous timeout (I-116). On N-290 the Intel desktop stayed up for the 900 s test, the first run to do so since I-116 appeared.

## 0.0.42 (booted: N-289, crashed at about 15 to 20 s with the I-116 rendezvous panic)

- Reverts the blanket rwlock spin from 0.0.40, which caused rendezvous panics (N-287, N-288).
- `xg_map_mmap` takes the lookup lock before `rcu_read_lock` instead, which fixes the sleeping-lock-in-RCU panic on WindowServer's mmap path.

## 0.0.41

- Interrupt and handler counts in `debug.xegfx_spin`, for the N-287 stall.
- XeGfxIntelFB 0.5 names the iGPU so About This Mac shows "Intel Xe Graphics".

## 0.0.40

- rwlocks spin inside critical sections, after WindowServer's mmap-offset lookup blocked under `rcu_read_lock` and panicked (N-286). Reverted in 0.0.42.

## 0.0.39

- Logs why a userptr hold fails (WindowServer execbuffer EFAULT, N-283).
- XeGfxIntelFB 0.3 clears the guard with a zero count.

## 0.0.38 and earlier

See the git history. 0.0.38 rebases syncobj wait deadlines from Darwin's CLOCK_MONOTONIC onto the shim's ktime; 0.0.37 returns `ETIME` for LinuxKPI's `ETIMEDOUT` so Mesa sees `VK_TIMEOUT`.
