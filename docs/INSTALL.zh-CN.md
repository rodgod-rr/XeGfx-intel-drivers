# 试装一个发布版

[English](INSTALL.md) · 简体中文

> 本译文对应 0.3.2。0.3.0 之后新增的内容由 AI 翻译，若有疑问请以[英文原文](INSTALL.md)为准，也欢迎指正。

**这是研究性代码。** 可能出现内核 panic 或黑屏。请留一条不依赖本驱动的退路：磁盘上保持原样不动的日常 OpenCore EFI，加上恢复模式（Recovery）。

思路是保持你日常使用的驱动不变。zip 里的 kext 只匹配伪设备 ID `ffff`，所以正常启动时它们都不会接管 GPU。U 盘上的第二份 EFI 才会给核显（iGPU）赋予这个 ID。没有 U 盘，就不会启用 XeGfx。

**应用会替你完成第 1、2 步。** [XeGfx Setup](APP.md) 会准备 U 盘并安装驱动，唯独日常 EFI 里的 `NVRAM` > `Delete` 那一行需要你自己处理。本页是手动方式，同时说明应用具体改了什么。

## 需要准备什么

- macOS 26（在 26.7.3 / 25G342 上编译；在 26.7.3 和 26.7.5 / 25G450 上测试；用户还报告 26.7.4，以及 Sequoia 15.8.3 和 15.8.4 可用），以及 Tiger Lake 及以后的 Intel 核显。每个版本都在 Dell G15 5530（`8086:a78b`）上测试；其他机器的用户反馈见 [GPU 列表](https://github.com/rodgod-rr/XeGfx-intel-drivers#which-gpus)。
- 固件：从 0.1.5 起，kext 已自带 Tiger Lake 到 Arrow Lake 各代的 GuC，无需额外添加。
- 让 AMFI 接受二进制文件的方法。它们是 ad hoc 签名的，在 AMFI 完全开启时 Metal 插件不会加载，屏幕可能一直黑着。到目前为止的反馈中，仅有 AMFIPass 都不够。XeGfx Setup 可以用你 Mac 上生成的密钥给它们签名，从而保持 AMFI 开启：见 [APP.md](APP.md#run-the-driver-with-amfi-on)。SIP 中也必须允许加载第三方 kext。本指南不会替你改动这两项。
- `/Library/Extensions` 中至少已有一个第三方 kext：安装脚本会与现有的辅助内核集合（auxiliary kernel collection）比对，一个都没有就会中止。
- 要用亮度调节：ACPI 中需要有 `PNLF` 设备（通常是常见的 `SSDT-PNLF`）。

## 1. 在 U 盘上准备测试 EFI

把你当前能正常用的 EFI 拷到 FAT32 格式的 U 盘上，然后**只改这份副本**（最后一行除外）：

| 位置 | 改动 |
|---|---|
| `DeviceProperties` > `PciRoot(0x0)/Pci(0x2,0x0)` | 只设 `device-id` = `FFFF0000`（data）。删除 `AAPL,ig-platform-id` 以及帧缓冲相关属性 |
| `Kernel` > `Add` | 禁用 WhateverGreen、WhateverXe、NootedBlue 和 XeGuC。P 核 / E 核改用 [IntelHybridCores](https://github.com/rodgod-rr/IntelHybridCores) 替代 CpuTopologyRebuild（仅限 macOS 26） |
| `Kernel` > `Block` | 不得屏蔽 `com.apple.iokit.IONDRVSupport` |
| `DeviceProperties` > NVIDIA GPU（双显卡笔记本） | 当 NVIDIA GPU 没有驱动时，设 `AAPL,iokit-ignore-ndrv` = `01000000`（data）；否则 Apple 的通用帧缓冲会接管它，睡眠会卡 30 秒且不出现锁屏 |
| `boot-args` | 添加 `xegfxboot=1`（0.3.0 及更早版本还需要 `-xegfxteste`）；移除上面那些 kext 的参数。若 NVIDIA GPU 用的是 NullMoth 驱动，另加 `-nvoff nvfb=0 nvaccel=0` |
| `NVRAM` > `Delete` | **两份** EFI 都要列入 `boot-args`，否则正常启动会继承 U 盘的参数 |

## 2. 在正常启动中安装

```sh
shasum -a 256 -c XeGfx-<version>.zip.sha256
unzip XeGfx-<version>.zip && cd XeGfx-<version>
sudo bash instalar.sh ensaio             # 在临时文件夹里构建新的内核集合，什么都不安装
sudo ADHOC=1 bash instalar.sh instalar   # ADHOC=1：确认你的 AMFI 配置接受 ad hoc 签名
```

脚本会备份辅助内核集合、拷入四个 kext 和 Metal 插件，并核对原有每个 kext 在新集合里都还在。旧版移植遗留的两个 kext `NMXGPU` 和 `NMXAccel` 若存在会被移到一边。输出信息是葡萄牙语。在测试启动（U 盘 EFI）下运行时脚本会拒绝执行。

## 3. 从 U 盘启动

安装后第一次启动，以及每次更新后第一次启动，会因为重新编译着色器而很慢；每个应用首次打开时也一样。后续启动会使用磁盘缓存。如果屏幕一直黑着，长按电源键，然后不插 U 盘启动。

## Safari 中的视频

Safari 的 GPU 进程拒绝映射我们的 Metal 插件，因此 Safari 里视频走 CPU 软解。zip 包里的 `optional/XeGfxWebKit.kext` 允许该进程映射我们的文件，且仅限该进程。它依赖 Lilu。只把它加到 U 盘的 EFI 里（`EFI/OC/Kexts`，并在 `Kernel` > `Add` 中排在 Lilu 之后），**绝不要**加到日常 EFI。关闭方式：`-xegfxwebkitoff`。
在 macOS 26 上需要 OpenCore 1.0.5 或更新（已用 1.0.8 测试）。0.1.4 和 0.1.5 里附带的版本会被所有 OpenCore 版本以 `Invalid Parameter` 拒绝；请用 0.1.3 或更后续版本里的那一份。

## 显示 mux 切换（beta）

适用于带显示 mux 的笔记本、固件处于混合模式、且已安装 NullMoth 3.3～3.4.1 的机器。仅在一台笔记本上测试过。请先保存好工作。

1. 安装 zip 文件夹里的两个 kext。XeGfx Setup 的 **Mux Switch** 标签页做的也是同一件事。

   ```sh
   sudo ADHOC=1 bash instalar.sh mux        # 或 ASSINA=<你的签名脚本>，同第 2 步
   ```

   只有 `NVRM.kext` 和 `NVRMFB.kext` 内部的程序会改动。如果 macOS 提示扩展已更新，请允许并重启。NullMoth 更新后需要重新执行一次。
2. 把 `xegfxmux=1 nvfbmuxpanel=1 nvrmmux=1 nvrmacpibl=1` 加入启动参数，**先在 U 盘上试**：`nvrmacpibl=1` 会让部分笔记本无法启动。少了最后两个参数时，面板会有画面但没有背光。
3. 重启，然后用 **Mux Switch** 标签页或 `sudo /Library/XeGfx-G15/xegfx-mux nvidia` 切换。

撤销：`sudo bash /Library/XeGfx-G15/instalar.sh mux-voltar`，然后重启。如果 Mac 起不来，请从 U 盘启动，或先加 `-nvoff`。
这两个 kext 是按 PolyForm Noncommercial 许可证修改的副本，并非 NullMoth 制作或支持：遇到问题请告诉我们，不要找他们。

## NVIDIA GPU 的 GC6（beta）

适用于 NVIDIA GPU 使用 NullMoth 驱动的笔记本。**默认关闭，已在两台笔记本上测试。** 开启后，没有应用使用 NVIDIA GPU 时它会进入睡眠（GC6），在笔记本允许时还会断电。它会自行唤醒；在测试机上，第一个需要它的应用大约要等一秒。

1. 安装 XeGfx 0.3.1 或更新版本，然后安装[显示 mux](#显示-mux-切换beta) 第 1 步里的两个 kext。那里的其他步骤在此不需要。
2. 把 `nvrmgc6=1` 加入启动参数，**先在 U 盘上试**。去掉 `nvrmdynpm`、`nvrtd3`，以及 `nvregdwords` 中以 `DynamicPowerManagement` 开头的内容：它们是同一功能的旧写法。XeGfx Setup 的 **Mux Switch** 标签页会完成这两件事。
3. 重启，让 NVIDIA GPU 闲置几分钟。标签页会显示状态；也可以执行 `ioreg -r -k NVRMGC6Status -d1 | grep NVRMGC6Status`。

你可能会看到：

- **笔记本是否允许断电，只有第一次带此参数启动后才知道。** 不允许时，GPU 会进入 GC6 但仍然通电，省电较少。`CutWhy` 给出原因。`nvrmgc6=2` 从不断电，可用于比较。
- 打开应用可能会短暂唤醒 GPU，即使该应用随后使用 Intel GPU：应用只要列出 GPU，NullMoth 的 Metal 插件就会启动 NVIDIA GPU。
- NVIDIA 自己的代码会对某些 GPU 拒绝 GC6。此时 `State` 为 `off`，`Why` 给出原因。
- **启动保护。** 每次带此参数的启动都算作未确认，直到 GPU 睡眠并恢复过一次，或 Mac 正常关机、重启。如果在此之前 Mac 卡死或断电，下一次启动会特意不启用 GC6，并保持这样，直到你在标签页中点击 **Try again…**，或执行 `sudo nvram nvrm-gc6-starts=%00` 并重启。之后才发生的卡死（例如 Mac 睡眠期间）保护机制看不到：请去掉该启动参数。

要恢复原状，从启动参数中去掉 `nvrmgc6=1` 并重启。

## 如果 XeGfx 不再自动启动

XeGfx 会在 NVRAM 中为每次启动计数，直到桌面运行满三分钟，或者在桌面出现约 10 秒后 Mac 正常关机、重启。如果某次启动卡死或断电，下一次启动就会关闭 XeGfx，此时没有 Metal（`stage 0 of 7`）。
如果那一次运行满三分钟，XeGfx 会自动再试一次；如果再次失败，它会保持关闭，直到你清除计数并重启：

`sudo nvram xegfx-boot-starts=%00; sudo nvram xeintelfb-starts=%00`

每条命令只写一个变量：一次给出两个时，`nvram` 只写入第一个。在某些 Mac 上还会显示 `Error creating CFTypeRef for value IONVRAM-SYNCNOW-PROPERTY`；值仍然已写入，可用 `nvram xegfx-boot-starts` 查看。

如果 macOS 拒绝该命令，请使用 OpenCore 的 **Reset NVRAM**。不要把这两个名字留在 `NVRAM > Delete` 中：那样每次启动都会清除计数，启动卡死之后就没有机制能关闭 XeGfx。

## 如果整台 Mac 卡死

适用于完全停住且没有 panic 报告的 Mac。它只做记录，不能防止卡死。

1. 在 boot-args 中加入 `xegfxbox=2` 并重启，照常使用。
2. 卡死时，记下时间以及还有什么有反应（指针、Caps Lock 灯、声音）。**等满两分钟**再按住电源键。它可能在一分钟后自行重启：那是记录器触发的 panic，是好结果。
3. 重新开机，在再次重启之前运行：

```bash
cd /Library/XeGfx-G15/logs && D=$(ls -d 2* | tail -2 | head -1) && zip ~/Desktop/xegfx-box.zip $D/box-*.txt $D/guarda.log $D/xegfx.log
```

4. 把 `xegfx-box.zip` 附到你的 issue；如果 `/Library/Logs/DiagnosticReports` 中有那个时间的 `.panic` 文件，也请附上。请说明你是否等了两分钟。
5. 用完后去掉 `xegfxbox=2`：它每秒都写磁盘。

## 回退（卸载）

`sudo bash instalar.sh voltar` 会移除全部内容并重建内核集合。从恢复模式执行：`bash "/Volumes/<data volume>/Library/XeGfx-G15/instalar.sh" voltar "/Volumes/<data volume>"`。

## 反馈测试结果

在测试启动下，用应用里的 **Send report…**，或执行 `bash report.sh > report.txt`，然后提交一份[测试报告](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/new/choose)。报告会去掉序列号、UUID 和用户名；发帖前请先自己看一遍。失败和成功一样有价值。

驱动加载时**不要**运行 `spindump` 或 `stackshot`：它们曾让另一台 G15 内核 panic。

| 启动参数 | 作用 |
|---|---|
| `-xeintelfbnomodes` | 只保留固件提供的分辨率和刷新率 |
| `xegfxmux=1` | **beta，需要更多测试（仅在一台 Dell G15 5530 上测过）。** 针对带显示 mux、且固件设为混合模式的笔记本：在 macOS 运行期间把内建屏幕切到 NVIDIA GPU 或切回。`sudo /Library/XeGfx-G15/xegfx-mux nvidia` 会切换并要求输入屏幕上显示的数字，只有确认后屏幕才留在 NVIDIA，否则会自动切回。`sudo /Library/XeGfx-G15/xegfx-mux intel` 切回 Intel，`/Library/XeGfx-G15/xegfx-mux status` 查询当前位置；重启后总是从 Intel GPU 开始。若屏幕已点亮但 20 秒内无画面，会自动切回。它需要 zip 里的两个 NullMoth kext 和另外三个启动参数：见 [显示 mux](#显示-mux-切换beta)。使用官方 3.4.1 时命令会提示并不做任何改动。手动方式：`sudo sysctl debug.xefb_mux=1`（关闭面板供电和链路）或 `2`（保留链路）放行面板，`0` 切回；经过 `debug.xefb_mux_back` 秒（20）后会自动切回。`3` 和 `4` 作用相同，同时通过 NVIDIA 定义的 ACPI 方法 `MXDS` 和 `MXDM`（Advanced Optimus 等）切换 mux。`debug.xefb_mux_info` 显示执行结果，`ioreg -l \| grep XeFBMuxSwitch` 可查看是否找到 mux 以及指向哪边。固件设置本身永不改动。**首次尝试前请保存好工作。** 如果你测试了，请在 issue 里告诉我们：机型、两块 GPU、`status` 的输出以及你看到的现象 |
| `nvrmgc6=1` | **beta，默认关闭，已在两台笔记本上测试。** 没有应用使用时 NVIDIA GPU 会睡眠，在笔记本允许时断电；`2` 从不断电。需要 zip 里的两个 NullMoth kext：见 [GC6](#nvidia-gpu-的-gc6beta) |
| `nvrmportd3=1` | 仅与 `nvrmgc6=1` 一起使用：Mac 睡眠期间，NVIDIA GPU 上游的 PCIe 端口也会下电。在 G15 上可用，但没有测得收益 |
| `xegfxboost=0` | 关闭自 0.3.1 起默认开启的一项功能（0.3.0 及更早版本需要 `xegfxboost=1`）：桌面画面掉帧时提高 GPU 最低频率，在最后一帧后 200 ms 降回。大于 1 的值保持开启，并作为以毫秒为单位的上限（默认 10000）：持续掉帧更久的负载（如视频）在结束前不会继续拉高频率。无需重启即可调整：`sudo sysctl debug.xeaccel_boost=0`、`debug.xeaccel_boost_max_ms` |
| `xegfxpm=0` | 关闭自 0.3.1 起默认开启的一项功能（0.3.0 及更早版本需要 `xegfxpm=1`）：睡眠前让 GPU 下来、唤醒后再拉起，适用于会切断 GPU 供电的睡眠（S3）以及 GPU 丢失的唤醒。已在两台笔记本上用 Deep Idle 试过，其中一台整夜睡眠、唤醒九次。S3 仍在测试中（[#39](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/39)）；休眠尚未试过。`xegfxpm=2` 还会在屏幕进入 DC9 后向 macOS 请求 GPU 的 PCI 功能进入 D3；可用，但目前尚未发现收益。`sudo sysctl debug.xegfx_pm=0`（或 `1`、`2`）无需重启即可生效；`debug.xegfx_pm_test=2` 可在清醒状态下试跑；`debug.xegfx_pm_info` 查看状态 |
| `xeintelfbpipemisc=1` | 按 Linux 的设置方式对 pipe 取整并保留精度，用于改善 6 bit 面板（display 12 和 13）上的渐变色带；`debug.xefb_pipe_misc` |
| `xeintelfbhidpi=1` | 实验性：最多五个大于面板分辨率的桌面，由显示引擎缩放到面板，从而让 macOS 以 2x 绘制（1080p 面板上「看起来像 1600x900」）。仅支持 Tiger Lake 与 Alder/Raptor Lake-S 的内建面板；预留约 32 MB；进入或退出这类档位时面板会黑一两秒。0.3.0 及更早版本中，系统设置只列出一次面板原生分辨率，即缩小后的 2x 桌面，可用 `g15/tela.swift` 选择普通的 1x 模式；之后的版本应同时列出两者（普通模式标为「低分辨率」）。`3` 保留旧列表 |
| `xegfxagdc_fbcapex=0` | 把色彩配置、夜览和 gamma 交回 GPU 处理。默认由显示引擎在 Tiger、Rocket、Alder 和 Raptor Lake 上应用；颜色不对时可试此项 |
| `-xeintelfbnopipetiming` | 当 EDID 里没有合适的时序时，不从显示硬件读取面板时序 |
| `-xeintelfbnobl` | 不提供亮度控制 |
| `xeintelfbaux=1` | 适用于通过显示线缆（AUX）而非 PWM 信号调节亮度的面板，多数 OLED 属于此类。仅在固件未留下运行中的 PWM 时才查找；默认关闭，已在两台笔记本上确认可用。3 按 0.3.0 的方式点亮面板，5 不使用 DPCD 0x344 的第 7 位，9 即使 PWM 正在运行也使用它（针对关闭后不再响应 PWM 的面板；仅在模拟笔记本上测试过）；也可用 `debug.xefb_aux`，`debug.xefb_aux_info` 显示结果 |
| `xeintelfbblmin=<0-64>` | 最低亮度，单位为 1/255（默认 13，除非固件表另有指定） |
| `xeintelfbrestore=<0-63>` | 在切断供电的睡眠（S3）之后，把显示硬件丢失的设置写回去，且只写丢失的部分：1 面板供电延时和背光周期，2 端口的 PHY，4 光标。8 用于 display 12 且适用于任何睡眠：pipe 的内存总线额度和行时间。32 还适用于面板任何一次关闭之后：面板自身的亮度设置，有些面板会忘记它。默认 47，即以上五项；15 不含最后一项。16 什么都不写回，只在日志中列出睡眠还改变了什么（S3 之后总会列出）。也可用 `debug.xefb_restore` |
| `-xeintelfboff` | 面板继续由 Apple 基础帧缓冲驱动 |
| `xeintelfbpower=<bits>` | 启动时的屏幕电源设置，取值同 `debug.xefb_power`（见 CHANGELOG 0.1.1）；G15 上为 249881。Alder/Raptor Lake-P、U、H、N：98304 在睡眠时关闭面板；229376 还启用 DC9，**目前仅在两台笔记本上验证通过**（Latitude 7430 `46a8`、ROG Zephyrus M16 `46a6`）：只在睡眠本来已正常的机器上尝试，并先用 `sudo sysctl debug.xefb_power=229376` 临时设置，重启即失效 |
| `-xefbsleep` | **允许系统睡眠**：不加它时帧缓冲会禁止睡眠（日志里出现 `sleep forbidden`）。它还会记录睡眠路径和 IOGraphics 握手；`sysctl debug.xefb_sleep_info`。笔记本本身必须能睡眠：在缺少或损坏 S3 的机器上，测试机使用 [S0ixStandby](https://github.com/labrouss/S0ixStandby)（Deep Idle；`ioreg -rd1 -c IOPMrootDomain \| grep DeepIdle` 应显示 `Yes`）。与之配合时仍要保留 `-xefbsleep`，并保持其 `-s0ixgpureset` 关闭。**真正的 S3 睡眠仍在测试中**（`pmset -g log` 里是 `Wake from Normal Sleep`；Deep Idle 则是 `Wake from Deep Idle`）。它会切断 GPU 供电：自 0.3.1 起 XeGfx 会在之后重新启动 GPU；自 0.3.2 起，[#39](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/39) 中的 XPS 13 9320 能恢复画面，但在 0.3.2-beta.1 上仍有一次唤醒失败。休眠尚未试过 |
| `xegfxdual=0\|1` | 双显卡模式（见 README）：不写 = 自动，0 = 关闭，1 = 开启；`debug.xeaccel_dual` |
| `-xegfxnoflip` | 把每一帧合成结果拷贝到面板，而不是直接扫描输出（0.1.3）；`debug.xeaccel_iop_xe_flip` |
| `xegfxdrain=0` | 刷新率不超过 75 Hz 时，某一帧迟到后不再清空屏幕队列，与 0.3.2 及更早版本相同（`debug.xeaccel_iop_xe_drain`） |
| `xeintelfbvblrest=0`、`xeintelfbvblclock=0` | 面板休息之后不再重新告知 macOS vblank 的时刻；或按 EDID 给出一帧的长度，与 0.3.2 及更早版本相同 |
| `xeintelfbext=0` | 仅用一台 DisplayPort 显示器时：不读取其名称，关闭再打开后也不恢复画面，与 0.3.2 及更早版本相同 |
| `xegfxflippause=0` | 高刷新率面板设为较低刷新率时（120 Hz 设为 60 或 48），像 0.3.1 及更早版本那样轮询每一帧，而不是睡眠等待其显示；`debug.xeaccel_iop_xe_flip_pause` 在下次启动前有效 |
| `xegfxagdc_scaled=0` | 在非面板原生分辨率下，macOS 每帧多复制一次整个屏幕，与 0.3.0 及更早版本相同；仅在这些分辨率下画面异常时可试此项 |
| `xegfxrevive=<0-100>` | 驱动已放弃的 GPU 在十分钟内最多重新启动几次（默认 3；0 = 从不）；`debug.xegfx_revive` |
| `-xegfxnoaging` | GPU 队列与 0.3.0 及更早版本相同：排在繁重程序之后的普通程序可能等待 2 秒（`debug.xegfx_aging`） |
| `-xegfxnovmstretch`、`-xegfxnovmkpages` | 新图像的内存逐页获取，且不为其页表保留内存，与 0.3.0 及更早版本相同（`debug.xegfx_vm_stretch`、`debug.xegfx_vm_kpages`） |
| `-xegfxnochunk` | 逐页处理 GPU 对象页，不使用清零预留区（0.1.3）；`debug.xegfx_vm_chunk`、`debug.xegfx_vm_pool`。内存超过 48 GB 时这是默认行为 |
| `-xegfxvmguard` | 按内存大小使用更大的就绪页储备（64 到 256 MB） |
| `-xegfxnovmguard` | 重新允许在一帧之内搜索连续内存，如 0.1.3 到 0.1.5（内存几乎用满时可能卡住屏幕） |
| `-xegfxfixedpool` | 就绪页储备保持启动时的大小，不随大桌面增长 |
| `-xegfxvmloose` | 16 页的块可来自内存任何位置，不请求连续内存；内存超过 48 GB 时也适用。仅用于测试；`debug.xegfx_vm_loose` |
| `-xegfxvmtrace` | 归还的图像内存保留 10 秒，之后对它的写入会记入日志（`LATE WRITE`）。仅用于测试 issue 32；`debug.xegfx_vm_trace` |
| `-xegfxchunk` | 内存超过 48 GB 时也使用 16 页的块；因 issue 32 的 panic，默认在这种机器上关闭。仅用于测试 |
| `xeintelfbscalerfix=0` | display 13：不设置在非原生分辨率下让扫描线保持位置的三个寄存器；仅在这些分辨率下画面倾斜时使用 |
| `xegfxbox=1` 或 `2` | 仅用于查明 Mac 为何整机卡死：持续记录直到最后一秒，见下文。`2` 还会在内核仍在运行时，让卡死的 Mac 在一分钟后 panic。平时不要使用：它每秒都写磁盘 |
| `-xegfxvtd` | 即使 VT-d 在转换核显自身的内存地址也照样启动；XeGfx 不支持这种情况（会停止并在日志中说明） |
| `-xegfxoff` | XeGfx 永不启动，无论有没有 `xegfxboot=1` |
| `xegfxvideo=0` | 禁用 Intel 视频解码器与编码器 |
| `-xegfxnovp9` | 不上报 VP9 硬件解码 |
| `-xegfxairplay` | AirPlay 镜像可以使用 Intel 的 H.264 编码器，从开机后的第二次镜像开始。默认关闭。一台 Latitude 7430 用它在电视上达到每秒 28 到 29 帧（[#35](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/35)） |
| `-xegfxwebkitoff` | 保持 XeGfxWebKit 关闭（仅在其被加载时有效） |

---

译文说明：中文版供阅读参考，命令、参数名与链接均保持英文原样；若与原文有出入，以 [INSTALL.md](INSTALL.md) 为准。译者：ARMINCHEN789（至 0.3.0）；之后的内容由 AI 翻译。
