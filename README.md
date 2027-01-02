# UniXNU · Dell Latitude 7455 (macOS on Snapdragon X Elite)

[![Stage 1 ESP](https://github.com/WsureDev/UniXNU-latitude-7455/actions/workflows/stage1-kernel.yml/badge.svg?branch=main)](https://github.com/WsureDev/UniXNU-latitude-7455/actions/workflows/stage1-kernel.yml)

Native **macOS 27.3 (`26C5035r`, arm64e, EL1 4 KiB XNU)** bring-up device repository for the
**Dell Latitude 7455** (Qualcomm Snapdragon X Elite `X1E-80-100`, Adreno X1-85), built on
[UniXNU](https://github.com/UniXNU/UniXNU) and derived from the verified same-SoC baseline
[ccmd16/UniXNU-yoga-slim7x](https://github.com/ccmd16/UniXNU-yoga-slim7x).

**In Chinese:** 这是在戴尔 Latitude 7455（骁龙 X Elite X1E-80-100，Adreno X1-85）上通过 UniXNU
原生 EL1 4KB 内核运行 macOS 27.3 的设备仓库。它与联想 Yoga Slim 7x（X1E-78-100）是同一颗
hamoa SoC、同一颗 GPU，Stage 1 基线完整继承自已实机验证的 ccmd16 仓库。

## Desktop reached on the Latitude 7455

The owner reached the macOS 27.3 desktop on e5ab065 and ran applications on
9dbfefa. Snapshot 5908 confirms V2 replay, per-cluster AMU telemetry and
read-only PCIe4 power observations. On that build the ELAN pad appeared as a
mouse and Wi-Fi remained unavailable.

### Wi-Fi diagnostics in macOS

The Latitude booted [`614faca`](https://github.com/WsureDev/UniXNU-latitude-7455/commit/614facaf721861188924214a5cd5c337afeccda1).
Snapshots 7062 and 7063 passed CRC checks. The automatic login sample
and manual sample 30 seconds later both contained 28 valid WLAN rows.
Both reported `wifi_ports=0`, `wifi_power=no_port`, no IO80211 controller
or interface and only the YogaEthernet placeholder on en0. The owner
could not enable Wi-Fi. The allocation failures from 6845 repeated.

#### Next hardware test · bounded physical allocations

The 128-page request with maximum page number `0xfffff` scanned only
2, 1 and 1 pages. The linear scan stops when the physical page exceeds
that maximum. This port stores adopted pages below the array in a radix
tree. A separate single-page path had dropped the physical maximum when
selecting `KMA_LOMEM`.

The [board patch](patches/xnu/thena-lowmem.patch) preserves a single
page's physical bound and extends XNU's contiguous allocator for requests
wholly below the array. It searches only the loader's eligible ranges
and checks the canonical page, managed bit and free queue under the
existing locks. It takes a run only when every page is available and
the normal free reserve is preserved. The same XNU collection, wiring
and zeroing rules then apply. No physical base or pool size is configured.

Boot and log in once. Compare both `alloc32` results with the matching
`lowmem` rows. Success on a 4 KiB system requires one verified page for
`page` and 128 for `mhi-sbl`, with the descriptor released in each case.
The test does not enable bus mastering or submit the buffers to the radio.
Device addressing, interrupts, firmware and a working network interface
remain open. Keep the previous EFI available until this kernel boots.

To test the allocator on a development host, run
`python3 tests/test-thena-lowmem.py /path/to/patched-xnu` after applying
the series. The harness compiles the affected functions with simulated
queues and mappings. It performs no hardware access.

#### Control-page baseline and data collection

On [`0ff3fd2`](https://github.com/WsureDev/UniXNU-latitude-7455/commit/0ff3fd28b21f00a26365691b5cd720a9c663430f)
the switch still had no effect. Two valid snapshots from the same run
(6844 and 6845) show the first WCN7850 control-page read on this board.
W3 restored the endpoint command and the borrowed mapping. AER error
registers stayed clear. MHI control and status were zero. BHI execution
environment 0 is consistent with PBL. The meaning of the reported MHI
version `0xdeadbeef` remains open. All 333,456 listed low pages were
already managed by XNU. A single-page allocation was out of range and
released. A contiguous 512 KiB allocation failed. Firmware loading and
device DMA have yet to start.

The [collector](tools/thena-wifi-probe.sh) and
[Aqua login agent](tools/org.unixnu.thena.wifi-probe.plist) are embedded
in the kernel. Both installed successfully on the Latitude with `614faca`.

1. Start the new external EFI and log in. Look in `~/Thena-WiFi-Logs/`
   for a `login` sample. Each file name includes the board commit, UTC
   timestamp, trigger and a unique suffix. The kernel reports the running
   revision through `kern.thena_revision`. Modified builds and exports
   without Git metadata report `unversioned`. An older kernel without this
   interface skips automatic sampling.
2. Try the switch, then double-click `~/WiFi-Probe.command`. If the shortcut
   is unavailable, run `/bin/sh /private/var/ngpu/bin/thena-wifi-probe.sh`
   without sudo. A new `manual` log leaves the earlier samples intact.
3. Compare `wifi_ports`, `wifi_power`, driver counts and default-route
   presence. `no_port` means Network Setup lists no Wi-Fi device. `unknown`
   means the query was inconclusive. Only the macOS observations are
   refreshed. The `Thena WLAN` rows come from the same immutable boot
   observation via `kern.thena_wlan`. The script never probes PCIe itself.

The collector makes no network requests and omits SSIDs, packet contents,
network addresses and user names. It leaves `~/log.txt` alone. Keep complete
logs private. A finished file ends in `result=complete`. If no sample
appears, check `Thena Probe revision` and `Thena Probe install` in the
external boot log. The script and agent return 0 on installation, -1
when unchanged, or a positive errno on failure. Installation runs after
the owner Data mount and before launchd. Conflicting files are preserved.

### Wireless bring-up · hardware baseline from snapshot 6581

On [`b0443fd`](https://github.com/WsureDev/UniXNU-latitude-7455/commit/b0443fdd7238ddbed5a265b083f569c5d6ec9878) the owner again reported no Wi-Fi. The macOS 27.3
registry put `en0` under [YogaEthernet](package/yoga-usb/YogaEthernet.cpp).
It supplies an early MAC address for TimeSync and WindowServer. Its
`outputPacket` frees each packet and returns `ENOBUFS`. The presence of
`airportd` or an Ethernet service cannot demonstrate a radio connection.

The WCN7850 and its root port were in D0 at Gen3 ×2. COMMAND was zero
on the endpoint and 3 on the root. The only enabled outbound region in
the inspected iATU range was CFG0 in slot 2. The endpoint reported
`BAR0=0x7c400004` and BAR1 zero. Windows assigned `0x7c400000–0x7c5fffff`
to both the adapter and its bridge. XNU reported 333,488 pages adopted
outside the initial span and zero refused. V2 replay took 497 ms with
987,832 allocated pages. The snapshot ran for about 2,069 seconds with
2,025 successful EC reads, zero failures and a peak of 70.9 °C.

#### Interpreting the boot diagnostics

This kernel tests the path to the chip before attempting a firmware
transfer. Wi-Fi scanning and association remain unavailable. Use the
external USB-C entry and keep the previous one available. No Terminal
commands or network credentials are needed. After an ordinary shutdown
read the external boot log and keep all `Thena WLAN` rows together.

| Phase | How to interpret the result |
|---|---|
| `rp mem`, `msi_ctrl`, `rp imsi`, `atu`, `mem` | Compare bridge forwarding, outbound routes and Memory Space Enable separately. MSI capability and controller state alone cannot show interrupt delivery. `enumerated ... read_only=1` ends the initial read-only pass. |
| `w3` | A separate, temporary transaction can program idle outbound slot 0 for the measured BAR and enable endpoint memory decoding. `borrowed` and `ep_write` identify changed resources. If either restoration flag is zero, suspend testing, power off and return to the previous EFI. Preserve the failure reason and AER readings. |
| `mhi`, `bhi` | The mapped control page is read-only. Compare MHI version, state, BHI offset, execution environment and errors. No doorbell, serial number or radio register window selector is accessed. |
| `dma32` | Compare the bootloader's outside and kept lists with the XNU adoption bitmap below 4 GiB. An unclaimed bit cannot establish that a page is safe to use. |
| `alloc32` | XNU separately requests one page and a 512 KiB contiguous MHI boot segment, checks each full physical range and releases any allocation. Neither allocation is given to hardware. An `ok` result applies only to that particular request. |
| `lowmem` | The first line shows the DRAM floor, first linear page and inclusive DMA32 ceiling as hexadecimal page numbers. A valid segment is checked page by page before release. Compare `pages` with `managed` (pmap), `radix` (managed below the array) and `mapped` (each virtual translation agrees with the descriptor). No allocated addresses are logged. |

The temporary mapping follows the [Snapdragon W3 probe](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/tools/stage1-kc/native-wifi/X1EWifiProbe.cpp)
and the [Linux MHI register layout](https://github.com/torvalds/linux/blob/4282ca8931bb8199f569bb2bb46752b22b6b31f4/drivers/bus/mhi/common.h).
The [board policy](package/yoga-usb/DellSafety.h) restricts access to the
measured allocation. The root bridge must already forward it. Both bus
masters must be off. The code checks the live link and identity again,
verifies writes by readback and restores the command and borrowed region
before releasing the mappings. A stalled controller can still hang a
guarded MMIO access. The stock TimeSync interface and the external data
layout are unchanged.

### Physical click repair · driver trace from snapshot 6581

On `b0443fd` the driver accepted 58 physical press/release pairs
(41 primary, 17 secondary) with no rejection or recovery release.
The native stack reached `0xf` with 52,850 submissions and zero errors.
Check actual UI response, dragging, taps and gestures separately.

On `40cc609` the owner reported that pressing, tapping and two-finger
clicking failed. USB snapshot 6137 recorded 11,171 precision reports,
11,166 native submissions, five fallback frames and zero MT submission
errors. The client attached (`stack=f`) and the peak was four contacts.
The driver had stopped forwarding the pad's switch to the working pointer
once the Apple multitouch client took control. We have no switch counts
from that build.

The repair follows the [other Latitude 7455 button route](https://github.com/ZoroHasaky/Hackintosh-Latitude-7455/blob/fbfb094727e9fe19046eb482011dca9666096eaf/tools/stage1-kc/native-input/SnapI2CHID/pointer.cpp#L181-L203)
and [Snapintosh's clickpad mapping](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/tools/stage1-kc/native-input/X1EClickpad.h#L4-L33).
Windows HID descriptor tests confirmed one switch in ELAN report `0x54`
and no pressure field. The independent pointer sends a secondary press
for two or more confident tips and a primary press otherwise, even with
no active tip. It keeps that choice until release. With native tracking
it sends only zero-motion button transitions. MT2 receives contacts with
the physical click bit clear. macOS retains ownership of tap gestures.

1. At login test a physical press. On the desktop test single clicks,
   dragging, release and a two-finger physical click. Check for duplicates.
2. In System Settings → Trackpad → Point & Click, enable Tap to click
   and choose a two-finger secondary click. Test both taps separately.
   The 26C5035r bridge personality defaults to `Clicking=0`. This is a
   device default, and a user's saved preference may differ.
3. Compare the new `Thena Click` counters before and after a physical
   press. `raw_down/raw_up` count switch edges. `left/right` count accepted
   downs, `released` counts normal ups and `neutral` counts recovery
   releases. `failed` counts rejected transitions. A tap alone should not
   increment these counters. Confirm the actual UI response separately.

### Peer integration V1 · snapshot 6137

The USB-C root, V2 data layout and GPU plugin are unchanged. V2 resumed
in 427 ms with 968,724 allocated pages. The read-only PCIe4 observer
found the WCN7850 endpoint at Gen3 ×2 in D0. Root COMMAND was `0x3`,
endpoint COMMAND was `0x0`, bus mastering was off on both and the sampled
AER error registers were zero. No WLAN firmware or DMA was enabled.

| Test on this Latitude | Evidence to collect |
|---|---|
| Boot from the existing USB-C system and sign in | Compare desktop, keyboard, pointer and existing files with 9dbfefa. Keep the previous EFI entry available for recovery. |
| Move, lift, then touch again | In `Thena MT`, `start=1` means the second HID service started. `stack` is a hex mask of interface (1), Apple driver (2), multitouch device (4) and user client (8). `stack=f` and increasing `native` indicate delivery to this stack. |
| Test tap-to-click, pinch and three-finger swipe | Check System Settings → Trackpad and enable tap-to-click if desired. The 26C5035r matching personality defaults to clicking off. Check each gesture separately. Verify a physical click, drag and release work exactly once. |
| Inspect `Thena WLAN` | Record `rp`, `ep`, `enumerated` or the exact `stop` stage and reason. Preserve the COMMAND, AER and link results from the same boot. The TimeSync en0 interface cannot establish wireless connectivity. |

The bridge uses the existing Dell I²C path and the [Snapintosh MT2 report
format](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/tools/stage1-kc/native-input/hid-mt2.c).
A [second Latitude](https://github.com/ZoroHasaky/Hackintosh-Latitude-7455/blob/fbfb094727e9fe19046eb482011dca9666096eaf/docs/zh-CN/dell-7455.md)
reported the same ELAN device. Windows HID parser checks on this unit
confirmed five parallel slots with confidence in bit 0 and tip in bit 1.
The driver selects one motion owner per gesture. It uses the original mouse when
the MT client is absent and recovers on failed submission. `fallback`
counts mouse-routed PTP frames, `tails` counts completion frames, and
`peak` counts simultaneous tips. The previous `padmode scroll` value
counts wheel translations before routing. Neither counter demonstrates a
gesture in an application. The tests and USB log contain no contact positions.

The Wi-Fi observer checks the controller and PHY state before PARF, then
the [address translation and aliasing rules](https://lists.openwall.net/linux-kernel/2024/08/14/1591)
before root configuration reads. It checks bus routing, power, link and
the outbound CFG0 window before accessing the WCN7850 configuration page.
The earlier observer on 40cc609 and b0443fd ended after enumeration.
The new control-page transaction above leaves the [peer bus master
change](https://github.com/sqlsec/Snapdragon-Hackintosh/pull/237) for
the firmware stage.

Run `bash tests/dell-bench.sh` on a build host for simulated MT2 and
PCIe4 tests. On the Latitude, `sh tools/sample-thena-macos.sh` optionally
reports service counts without collecting input data or network names.

[整机功能图谱和采样指南 · 20 个模块，112 项核对](docs/thena-yoga-map.md) ·
[First desktop and copy benchmarks](docs/thena-desktop.md) ·
[Public test log](https://github.com/WsureDev/UniXNU-latitude-7455/discussions/1)

For an optional local inventory, run `/bin/sh tools/sample-thena-macos.sh`
from a checkout on macOS. It needs no administrator rights or network access.
Do not post full registry dumps or account and wireless identifiers.

## Earlier bring-up

> **目前仅限外置 USB-C 实验，EC 主动风扇控温已在实机跑通。** 机主在 `8dc27b3`（快照 2031）实测 291.4 秒：7 通道 `STMP(0x01..0x07)` 278/278 次写入零错误，`RFAN(0)` 由停止态 `0xFFFFFF` 转为有效运行态 `000001`，峰值温度压制在 **65.8°C** 并主动回落至 **54.7°C**；外置虚拟盘的 `DiskArbitration` 修复弹窗已消除。
> `ba3a440`（快照 3361）实机确认 `YogaDataStore` 亚秒级恢复（`637 ms` 打开 `758,137` 页），内核内置 `unixnu-absentd`（PID 335）与 `.skipbuddy` 彻底解除 `AccessibilitySetup` / `CloudConfiguration`（DEP）阻塞，顺利点击通过离线联网确认与「数据与隐私」（`xid=1943`、`759,529` 页、稳态 **54.6°C**）；并精准定位进入「创建电脑账户」前失败重启的根因：上游种子镜像的 APFS `Data` 卷超级块 `apfs_role=0x0000`（未标记 `APFS_VOL_ROLE_DATA=0x0040`），导致 `Setup Assistant` 调用 `+[ADMSystem currentSystem]` 校验角色返回 `nil` 触发 `SIGTRAP`（退出码 `5`），随后 `loginwindow` 在 60 秒后执行重启。`b0b1e8f`（快照 3632）进一步证实：在无 APFS Volume Group 的双容器结构下直接把盘面 `apfs_role` 设为 `0x0040` 会触发 `Sandbox.kext` 关闭 root translation（`_is_root_translation_enabled=0`），导致早期启动结束后的同步任务 `BootCacheControl tag`（PID 98）阻塞、`launchd` 无法拉起 `WindowServer`；而反汇编确认用户态 `ADMSystem`/`APFSVolumeRole` 与 `StorageKit`/`IASUtilities` 仅读取 `IORegistry` 中 `AppleAPFSVolume` 的 `"RoleValue"=0x0040` 与 `"Role"=("Data")`。当前提交在 `YogaDataStore::open()` 挂载前自动将盘面 `apfs_role` 幂等恢复为 `0x0000` 以保持早期启动兼容，并在早期启动完成后（`diskarbitrationd` / GUI 启动时）向 `IORegistry` 动态发布 `Data` 角色属性。详见[版本与实测记录](#机主复测与限时硬件检查)。
> 旧版 `v0.1.0-stage1` 仍使用 Yoga 控制器地址。请勿用旧版工件判断本次修改是否生效。

## First login on the 7455

[Snapshot 4296](https://github.com/WsureDev/UniXNU-latitude-7455/discussions/1#discussioncomment-20966145)
on `c93e778` reached the password screen after Setup Assistant. Initial password
creation failed in OpenDirectory when creating an AKS verifier (0xe00002c7).
An administrator record and home existed, but ShadowHashData was absent.
The trace did not identify the failing selector. That run stopped before the desktop.

The experimental Login path uses a **separate** newly provisioned APFS Data
overlay. It requires a normal password login for a new local test account.
No account from the original Setup store is changed or migrated. This is
a software-only test system. SEP, SecureToken and FileVault support have
not been established. Do not use personal credentials.

* Keep the old `ydc` menu for the 16 GiB store. The new `yd2` argument is a
  mutually exclusive exFAT cluster number for the provisioned YOGADST2 file.
  The kernel verifies both pairs of anchors and the geometry from
  `package/yoga-usb/DellStoreLayout.h` before opening it. Blank V2 files fail
  closed. There is no replay from V1 into V2. Never specify a cluster by hand.
* Data publication follows the real open result, independent of elapsed time.
  Temperature and sensor protection remain active.
* AKS error events carry selector and scalar counts only alongside pid and
  result. Periodic aggregate counters include repeats. No fixed open sleep,
  credential bytes or automatic login. System keychain handle -6 is distinct
  from a per-user handle.

**Desktop confirmed on e5ab065.** V2 opened in 300 ms in snapshot 5500.
Snapshot 5908 resumed the same 829,502 allocations in 425 ms. File contents still need a separate check.

## ELAN 04f3:32fb pointer and scrolling

The owner reported slow motion on `c93e778`. USB snapshot 4296 recorded
5,323 pad reports and 5,296 active reports accepted, with zero refusals.
The old logger discarded every positive interval in unlimited runs. Its zero
pair count tells us nothing about display latency or pointer gain.

Windows HidP caps on this 7455 show report 0x54 spanning 3,528 × 2,431
counts across 114.40 × 79.40 mm (unit 0x11, exponent −3 cm). After reset
the desktop driver checks the configuration collection and TX FIFO before
requesting [PTP input mode 3](https://learn.microsoft.com/en-us/windows-hardware/design/component-guidelines/touchpad-configuration-collection)
via Feature 0x03. This selection is volatile. A missing feature or clean
rejection leaves the relative mouse path available.

* One finger forwards full signed 16-bit relative motion, about 783 and
  778 counts per inch respectively. Acceleration is left to macOS. A
  change of contact set establishes a new origin.
* Two fingers emit Wheel and AC Pan from their centroid. Both axes retain
  fractional steps and use the physical span above and the
  [IOHID default wheel resolution](https://github.com/apple-oss-distributions/IOHIDFamily/blob/main/IOHIDFamily/IOHIDEventService.cpp)
  of nine steps per inch. The host replay checks whole-pad motion,
  individual small steps, reordered contacts and physical button release.
* Check `Thena PTP` and `Thena padmode` for the actual result and report
  mix. `Thena padtime` measures accepted activity until a changed frame
  finishes copying. Other animations can contribute to that interval.
  No key data or contact coordinates are recorded.
* Existing Dell temperature, sensor and bus safety settings live in
  `package/yoga-usb/DellSafety.h`. The GUI has no elapsed-time cutoff.

**Precision mode confirmed on e5ab065.** Snapshot 5500 reports 15,983
precision reports, no relative reports and just two two-tip frames with
no emitted scroll. Snapshot 5908 adds 27,437 precision reports, 2,234 two-tip
frames and 238 scroll emissions. Still check tracking at low and high speeds,
physical click and drag, and both scroll axes. Firmware tap-to-click
may be unavailable in precision mode. The driver has no tap recognizer.

## Hardware target

| Component | Dell Latitude 7455 | 与 Yoga Slim 7x 基线的关系 |
| --- | --- | --- |
| SoC | Snapdragon X Elite `X1E-80-100`（12× Oryon v1，3 簇，双核 boost 4.0 GHz） | 同硅片，仅频率 bin 不同 |
| GPU | Adreno X1-85（chip id `0x43050c01`，A7xx） | **完全相同** |
| DRAM | 高配 32 GiB，hamoa 内存布局（低窗 + 0x8_8000_4000 高窗） | 相同 |
| Display | 14″ 2560×1600 eDP 触摸屏，面板 ID **LGD 0x0754**（走 mdss_dp3） | 面板不同；Stage 1 只用 UEFI GOP |
| Keyboard/Touchpad | HID-over-I²C：i2c0 `0x5` / `0x2c`，描述符寄存器 `0x20` | 地址不同（Yoga 是 0x15/0x3a/0x2c@0x1） |
| Touchscreen | 实际枚举在 `0x34`，VID:PID `1FD2:B011`（DT 里写 0x09 是错的） | 无对应（Yoga 是 Goodix 27C6:0123） |
| Audio | 4× WSA8845（swr0/swr3，**拓扑与 Yoga 逐字节一致**）+ **WCD9385** 耳机 codec（swr1/swr2）+ VA DMIC | 扬声器完全一致；WCD9385 是 Yoga 没有的独有部件 |
| Camera | OV02E10 RGB + Himax HM1092 IR（CCI/MIPI，未列入任何阶段） | 同架构，均不计划支持 |
| Wi-Fi/BT | WCN7850（pci `17cb:1107`），BT 走 uart14 | **完全相同** |
| Storage | NVMe（pcie6a）；Stage 1 外置 USB 根 | 相同方案 |
| UEFI | Insyde，BIOS 2.16.0 起步，GOP + 外置 USB ESP 引导 | 同机制 |

Board facts 的出处：主线 Linux
[`x1e80100-dell-latitude-7455.dts`](https://github.com/torvalds/linux/blob/master/arch/arm64/boot/dts/qcom/x1e80100-dell-latitude-7455.dts)
与 [`x1-dell-thena.dtsi`](https://github.com/torvalds/linux/blob/master/arch/arm64/boot/dts/qcom/x1-dell-thena.dtsi)，
以及 [mcclory/ubuntu-latitude-7455](https://github.com/mcclory/ubuntu-latitude-7455) 的实测记录。

## Bring-up stages

- **Stage 0** 公开仓库的 CI 可生成 Stage 1 外置引导包。机主本地分支另用 MM1 构建，已进入外置实机验证。
- **Stage 1**：真机首次从外置 USB ESP 引导，EL1 内核 + GOP 控制台出字（`vc-text=1`）。
- **Stage 2**：USB 根 → 内置 NVMe，进 macOS 基础系统（BaseSystem）。
- **Stage 3**：Adreno X1-85 硬件加速（继承 Yoga 的 NativeMetal addon）。
- **Stage 4**：I²C-HID 键盘/触控板（thena 地址）、电源/电池。
- **Stage 5**：Wi-Fi（WCN7850）、音频外放（WSA8845 拓扑一致）、可选 WCD9385 耳机。

## Building (CI)

每次 push 到 `main` 自动触发 [stage1-kernel.yml](.github/workflows/stage1-kernel.yml)
（macOS runner，约 1–2 小时），产出：

- `latitude-7455-usb-root-esp` — 可部署到外置 FAT32 ESP 的完整包
- `latitude-7455-prelinked-kernel` — 预链接内核 + 绑定报告
- `latitude-7455-usb-root-logs` — 构建日志

机主另用 MM1 构建实机测试包。请按提交号区分本地包、GitHub Actions 工件和上游预发布包。

## 现在能不能安装？/ Can I install it now?

以下区分上游公开包与机主本地实验结果。

| 能力 | 现在 | 说明 |
| --- | --- | --- |
| 外置 USB 引导试验 | 已在特定机器验证 | 机主本地分支使用左侧中间 USB-C 直连 JMicron 硬盘盒。上游预发布包使用不同控制器配置 |
| 外置 Data 跨启动回放 | `3779155` 在 123.19 秒内回放 92,487 条日志，累计提交 119,031 条记录写满 4 GiB 日志 | 新增 16 GiB 原地页映射存储 `YogaDataStore`（`ydc`），首次引导自动无损迁移旧日志，后续覆盖写零空间膨胀且亚秒级恢复 |
| 进入 macOS 图形设置 | `ba3a440` 已在 `637 ms` 恢复存储并顺利通过辅助功能、离线联网与数据与隐私页面 | `YogaDataStore` 保持/自动恢复分容器盘面 `apfs_role=0x0000` 消除早期启动阻塞，并由内核在早期启动完成后向 `IORegistry` 发布 `Role=Data` / `RoleValue=0x0040` 以通过 `+[ADMSystem currentSystem]` 建号校验 |
| 风扇与散热 | `8dc27b3` 七通道 `STMP(0x01..0x07)` 实机激活风扇（278/278 次成功） | 291.4 秒全程峰值仅 **65.8°C**，后段主动降温至 **54.7°C** |
| 安装至内置 NVMe 或日常使用 | 暂停 | 当前测试仅限外置盘，未验证完整输入和电源管理 |

> 上游 `v0.1.0-stage1` 与当前 USB-C 版本的控制器配置不同。Actions 工件绑定 macOS 27.3 `26C5035r`，**7 天后过期**。所有实验只碰外置 USB，内置盘与 Windows 引导项保持不动。

### 阶段 A — 只验证引导的上游流程

1. 准备一个 U 盘（≥ 1 GB），在 Windows 上用 `diskpart` 建 **GPT + FAT32** 分区（分区类型设为 EFI System），或直接用 Rufus 生成空白的 GPT/FAT32 盘。
2. 解压 `latitude-7455-usb-root-esp.zip` 到该 FAT32 分区**根目录**，保持相对路径（应有 `EFI/BOOT/BOOTAA64.EFI`、`EFI/UniXNU/…`、`manifest.json`）。
3. 开机按 **F12**，选 USB 设备引导，进入 UniXNU 菜单（两项：「UniXNU macOS 27.3 (Latitude 7455)」与「Restart」）。
4. 选第一项。控制台会开始打印内核早期日志（`vc-text=1`）。**Stage 1 没有可挂载的根卷，预期在内核启动后半段 panic** —— 这不是失败，是我们要的第一份数据。
5. 回传：屏幕照片/录像 + U 盘上的 `EFI/UniXNU/yoga-boot.log`（如果生成）。

这一步能回答三个关键未知数：UEFI 交给 DarwinBoot 时是否在 EL2、内存图是否与 Yoga 基线一致、内核能否在 X1E-80-100 上跑到 root mount。

### 阶段 B — 完整 USB 根（阶段 A 通过后再做）

目的：把 macOS SystemOS/Data 放到外置盘的**连续分区**上，让 `ShengUfs` 源存储运行时挂载根卷。
流程沿用 Yoga 基线的 `tools/build-usb-root.py` 和 `tools/deploy-usb-root.ps1`。

#### Latitude 7455 左侧中间 USB-C 直连测试

机主提供的原版启动录像和照片显示 `xHCI init step 4, storage step 2` 和 `IO reads=0`。
换读卡器后，Windows 的 `pnputil /enum-devices /connected /class USB /relations /resources`
显示 `067B:2731` 直连 `QCOM0D08` 的根集线器，控制器地址为 `0x0A400000`。
这次 Windows 枚举与原版启动是两次独立观察。新地址的 DMA 和 XNU 端口枚举尚待验证。

机主在 2026-12-28 使用 `5a7f32b`，简单 USB-A 读卡器没有出现在 F12。
换用左侧中间 USB-C 的扩展坞后，XNU 最后一屏显示 USB-A 的 port、speed 和 IO reads 都为 0。
该扩展坞的读卡器在 Windows 属于 QCOM0C8C 的两级集线器，留待后续适配。

机主随后报告 USB-A 不能触发硬盘盒引导。录像 017 对应独立的 USB-A 实验分支 `bb34e7c`，该版本未合入 USB-C 主线。
左侧中间 USB-C 直连 JMicron 时，机主录像 017
的 00:19 可见 F12 项，00:27 进入 UniXNU 的 `built-in configuration`，01:30 可见
UEFI:NTFS 在旧分区查找 `efi\boot\bootaa64.efi` 返回 `[14] Not Found`。这轮没有看到 XNU。
Windows 的同一台机器上，`pnputil /enum-devices /connected /class USB /properties /resources`
和筛选 `USB\VID_152D&PID_0583` 的位置属性可核对 URS1/USB1、QCOM0C8C、0x0A800000、根端口 2。
该桥在先前 USB-A 观察中有 BOT 备用设置 0 和 UAS 备用设置 1。

机主在 2026-12-28 的录像 018 和照片 019–023 记录了 `b16de6b` 在原生 ESP 上的启动。
约 00:10 见 USB-C 菜单，00:26 见 `SourceStorage.cpp:99`。照片 020 和 022 可读到
`0x0a800000 init=4 step=2 port=2 speed=5 id=0000:0000 sectors=0`，端口 2 的 PORTSC
在控制器初始化前为 `024002c0`，随后为 `00001603`，`resets=0 cmd=10 cc=1 fail=4`。
按当时的驱动代码，分址命令返回 USB 事务错误，后续释放槽位成功。尚未读出设备描述符或根镜像。
跳过端口复位是否造成这次错误仍需验证。

`8d46814` 限定直连端口 2 先热复位，等待链路稳定后再分址。仅在分址返回错误码 4 且成功释放槽位后
重试，最多发三次分址命令。按次序记录热复位、温复位、热复位及每次分址结果。
`Dell ENUM` 的 `addrCC` 为 1 表示分址成功，为 0 表示未取到完成码，须结合 `tries`、
`Dell RESET` 中复位后和分址后的两次端口值与 `Dell BOT` 判断。参见
[xHCI 规范第 4.6.5 节](https://cdrdv2-public.intel.com/625472/625472_xHCI_Rev1_2b.pdf)。

此分支只给该外置硬盘盒使用。接在左侧中间 USB-C，不接 HUB，靠屏幕的接口留给电源。
用 GPT、2 GiB FAT32 ESP 和 exFAT 数据分区。将 AA64 入口、`EFI/UniXNU/unixnu.toml`
及 Payloads 放到同一个 ESP。根镜像和日志必须按此盘新算物理位置，禁止沿用之前 NTFS 的位置。
关闭共用该控制器的 CDC。先核对 F12、USB-C 菜单，再拍摄 Dell USB-C、PORTSC、BOT、
SHNGROOT 和最后报错，提交前去除序列号。不要操作内置磁盘和 Windows 启动项。

#### USB-C 根盘通过后的图形测试

2026-12-28，机主使用 `8d46814` 在相同的左侧中间 USB-C 直连硬盘盒上启动。
机主 Pocket 录像、照片与本机读取的启动日志快照 141 显示，端口 2 热复位后
`tries=1 addrCC=1/0/0`，`SHNGROOT OK`，BSD 根为 disk9s1。PID 1 执行 launchd，
PID 110 执行 loginwindow。末次统计为根盘读取 65147 次、错误 0，Data 读取 3696 次、
写入 11797 次、失败 0。该轮没有用到分址重试。

GPU 自检 `st=0x0`，插件 5 个文件写入成功，WindowServer 打开 AGXAccelerator 类型
16711 成功。WindowServer 在 PID 105 到 608 之间共 14 次因信号 6 退出。
显示客户端累计 60，`validated=0 copies=0`。看到了文字控制台，桌面尚未验证。
机主在 Windows 下的 AUO0BA4 EDID 显示 2560×1600、301×188 mm。只设置 216 dpi
提示，复制时遵守 GOP 的 2560×1596、每行 10240 字节，不扩展显存映射。

同芯片 [Yoga 实测记录](https://github.com/ccmd16/UniXNU-yoga-slim7x/blob/2ad5ffd9a88fc9cc5e6eb3a124ef29a65edeb5f5/porting.toml#L155)
把类似崩溃定位到 Metal 格式 550。此分支参考 ccmd16 的 `9a5a6e7`、`08ca574` 和
`ff7aa8e`，在 NativeMetal 导入时适配 550–555，对双平面 `b3a8` 的颜色平面做有界
CPU 转换，只输出普通 BGRA。未验证 HDR 色彩精度。Dell 日志没有给出触发崩溃的像素格式，
这仍是待验证的假设。沿用原有 USB、GPU 中断及命令提交路径。

#### 机主复测与限时硬件检查

2026-12-28，机主用 `fb5cb64` 从同一硬盘盒直连左侧中间 USB-C 进入 Hello 和键盘连接向导。
内置键盘与触摸板都无响应。机主反映机身发热、未察觉风扇转动，随后屏幕黑掉、电源灯仍亮，长按电源键才关机。
请暂停普通 macOS 引导，先在机器冷却后使用戴尔开机诊断检查散热。如果风扇报错、机身异常发热或有异味，
请停用并联系戴尔。下列版本仅用于开发测试，不能用于内置盘安装。

快照 384 记录了 PSCI 启动 12/12 个核，计时器与核间中断掩码均达到 `0xfff`。WindowServer 启动一次，
日志没有记录它退出或内核 panic。根盘读 47959 次，Data 读 1649 次、写 4726 次，末次统计未报错。
图形计数最后一次可见时仍为零，机主之后亲眼看到图形界面。独立写日志线程持续到约 1489 秒。
这组证据无法判定黑屏是显示休眠、卡死还是过热，也无法确认具体像素格式或硬件加速状态。

Windows 设备能力和本机 ACPI 表共同确认了下列输入设备。总线为 QUP0 SE0，HID 描述寄存器均为 `0x20`。
[Linux thena 板级描述](https://github.com/torvalds/linux/blob/a79543c10b2022bbe6bc557a4c2f945f3b959e9e/arch/arm64/boot/dts/qcom/x1-dell-thena.dtsi#L797)
也列出了这两个地址和低电平中断。

| 设备 | 供应商与产品 | 从地址 | GPIO | 已核对的报告 |
|---|---|---|---|---|
| QTEC0001 键盘 | `6243:0000` | `0x05` | 67 | ID 1，9 字节 |
| DELL04F3 触摸板 | `04f3:32fb` | `0x2c` | 3 | ID 1，9 字节。ID 84，29 字节 |

BIOS 2.17.0 将 `TZ98` 的主动散热设备关联到 `FECI`。EC 位于另一条总线 QUP0 SE5。
12 月 25 日戴尔历史统计中的处理器风扇峰值为 4108 RPM，平均值为 2619 RPM。
该记录不代表当前转速。主板热敏电阻的 Windows ADC 通道已确定，EC 端顺序仍未核实。
早期限时诊断只读取 TSENS。自 `099c7a2` 起，Setup 和 Temporary 默认通过 SE5 向 EC 上报温度并读取风扇响应。实际转速和散热效果仍需独立核实。

| Git 版本 | 行为 | 验证范围 |
|---|---|---|
| `fb5cb64` | 早期桌面版本 | 实机看到 Hello，有上述异常，暂停使用 |
| `12fbda9` | 第一版短测 | 实机快照 388，首次测温前置检查未通过，机主观察到自动关机 |
| `1713d13` | 每轮重扫全部测点 | 实机快照 390，末轮 49 个点有效，因缺测关机 |
| `14fa313` | 限时窗口内重读缺失点，保留历史回退点 | 实机快照 401，按时完成，设备确认复位，两个输入帧计数均为 0 |
| `728ed42` | 核对报告描述符、补充 QTEC 上电命令，增加活动提示和统计 | 实机快照 419 验证双设备有效输入。已归档 |
| `c043be7` | 最长约 120 秒的键鼠实验。把两种触摸板格式转为相对指针，支持实体按键 | MM1 构建及 334 个 IOHIDDevice 接口校验通过，未上机 |
| `64d5aa9` | 合并已实测的枚举与限时图形输入，等待显示和外置盘同时就绪 | 已上机，第一次触摸板可控制指针但闪白，后两次关机。已归档 |
| `224ff56` | 等待 GPU 写完再拷贝，减少写屏，新增显示与测温统计 | 两次未进入图形界面，电源灯熄灭。已归档 |
| `b61b22c` | 缺少有效位时立即重读，缩短重点时段记录间隔 | 机主确认两次自动断电，末次记录均约 34.6 秒 |
| `595ebf7` | 按温度调整读盘等待，改进总线忙碌时的日志写入 | 快照 736，进入图形界面，触摸板卡顿，未见闪白，自动断电 |
| `3a5926d` | 减少重复转换和长等待时的重查，增加画面耗时统计 | 快照 870，语言页上下键有效，指针仍有延迟，到达测试时限 |
| `8e97d4c` | 缩短活动时的轮询间隔并复用映射 | 快照 987，语言或地区页自动断电，未记录停止原因 |
| `691d9f9` | 首次拷贝后最多 15 分钟，启用外置 Data 记录 | 快照 1110，进入语言或地区选择页后断电，已确认写入 |
| `d305380` | 根据温度和输入直接限制显示队列，复用现有 Data | 快照 1313，首个窗口等待结束时 Data 仍未就绪 |
| `3420c4f` | 预读 64 KiB 日志并等待 Data 就绪 | 快照 1394，回放 27,992 条记录，启动 launchd 后约在开机第 73.5 秒断电 |
| `099c7a2` | 调整热保护，单通道上报 SoC 温度并读取风扇响应 | 快照 1597，运行至 180.1 秒时限，Data 回放后未发布 AGXAccelerator |
| `f0a798f` | Data 回放后重试 GPU 初始化，处理 SE5 残留接收中断 | 快照 1807，进入语言选择页，出现磁盘修复弹窗，风扇未转并触发热保护 |
| `8dc27b3` | 增加六路估算温度上报，调整虚拟启动盘属性 | MM1 构建及产物校验通过，待实机复测 |

`64d5aa9`、`224ff56`、`b61b22c`、`595ebf7`、`3a5926d` 和 `8e97d4c` 从外置根盘与日志区核对后的硬件检查开始计时，约 120 秒包含图形系统加载。必要测点缺失、无效或达到 65°C 时请求关机。
65°C 是上述早期版本的实验上限。温度精度和长时间散热仍未验证。暂停不限时桌面和内盘安装。
`691d9f9 Setup` 和 `d305380 Setup` 将初始化写入独立的外置 Data 文件，临时版仍写内存。使用专用测试密码，不要登录个人账户或存放资料。
没有多指手势、媒体键或触摸屏支持。

下文各版操作步骤仅对应当时的测试包。后续复测需记录所用版本、风扇实际状态、`Thena ec` 原始响应、温度峰值与最终停止原因，并核对语言选择后是否仍有磁盘修复弹窗。
若发热异常、黑屏后电源灯持续亮或停滞，立即停止。不要反复重启。
回来后仅提取快照编号、温度、状态与统计计数。成功提交报告不等于指针已移动。
保留原始日志、固件、ACPI 表、磁盘身份和照片在机主设备，公开材料须去除标识。

#### 第 388 份快照与逐点测温

机主于 2026-12-28 运行 `12fbda9`，观察到跑码结束后关机。对原硬盘盒的只读解析确认 CRC 正确，
外置根头、端口 2 和日志区均已通过检查。快照没有设置 panic 标记，也没有进入用户空间。

| XNU 时间 | 记录 |
|---|---|
| 6.547105 秒 | `Thena bench`，固件的关机能力查询返回 0 |
| 6.565547 至 6.625503 秒 | 四组版本都是 `20080000`，控制值依次为 `9d60fff9 / 9d603ff9 / 9d603ff9 / 9d63fff9` |
| 6.645492 秒 | `invalid`，第 1 轮，`bus=0 hw=0`。随后代码请求关机 |

间隔 98,387 微秒只计算到末条状态，无法据此确定固件断电时刻。四组的版本、使能、复位和温度格式满足旧版前置条件。
结合旧代码和四组 `ready=0 fault=0` 可推断 `TRDY` 低位全为 0。该版在访问单个测点的状态之前就跳过了整组。
`valid=0` 与 `temp_dC=0` 均为初始值。本次既没有可判定的温度，也没有执行内置输入测试。
机主报告 Dell 风扇诊断很短，看到转速设置和返回值。仍缺实际持续转动和散热正常的证据。

`1713d13` 使用 [Hamoa 的 4 组地址和测点](https://github.com/torvalds/linux/blob/a79543c10b2022bbe6bc557a4c2f945f3b959e9e/arch/arm64/boot/dts/qcom/hamoa.dtsi#L2755)。
参考 [v2 寄存器定义](https://github.com/torvalds/linux/blob/a79543c10b2022bbe6bc557a4c2f945f3b959e9e/drivers/thermal/qcom/tsens-v2.c#L128)和
[上游读取流程](https://github.com/torvalds/linux/blob/a79543c10b2022bbe6bc557a4c2f945f3b959e9e/drivers/thermal/qcom/tsens.c#L329)，只记录 `TRDY`，每个读数必须在同一状态字中具有
有效位 21，低 12 位按带符号十分之一摄氏度解码。即使连续两次得到相同数值，也不接受缺少有效位的读数。
四组使能掩码限定为 `1fff / 07ff / 07ff / 7fff`，共 50 个测点。任一低于 5°C 或高于 150°C 的读数判作无效。
仅在缺少有效位且没有高温或其他错误时重读，最多 3 轮，每轮单独检查全部测点。启用输入前复测。
GENI 只在自身传输未完成时尝试[取消和中止](https://github.com/torvalds/linux/blob/a79543c10b2022bbe6bc557a4c2f945f3b959e9e/include/linux/soc/qcom/geni-se.h#L198)，
发现已有活动命令就退出。只记录总线状态和汇总计数，不记录按键或触摸坐标。

在 NAS 和 MM1 执行 `bash tests/dell-bench.sh`，单元测试和两种模式各 23 个模拟场景通过。
包括与快照 388 同样的版本、控制值和全局位，测点温度及总线响应均由测试生成。MM1 离线构建的
内核 SHA-256 为 `0e96b716b999bf1ac6e0fab3fba3d2c738f18710758d1c31d6dadcad45c9af60`。核对成品的测温、关机调用及输入掩码，未链接桌面 HID 发布路径。
当时的更新、回退至 `12fbda9` 均通过 Windows 临时目录模拟。没有用托管 CI。

#### 第 390 份快照与测温窗口

2026-12-28，机主报告 `1713d13` 跑码后关机。原外置盘第 390 份快照校验通过。
从 `Thena bench` 的 6.643606 秒到 `invalid` 的 6.761409 秒相隔 117.803 毫秒。
时间截止于日志标记。未设置 panic 标志，未启动用户空间，也未开启键鼠总线。

| 测温组 | 最后一轮有效掩码 | 有效数 | 已读测点最高温度 |
|---|---|---|---|
| 0 | `1fff` | 13 / 13 | 40.5°C |
| 1 | `07fb` | 10 / 11 | 41.7°C |
| 2 | `07ff` | 11 / 11 | 43.6°C |
| 3 | `7fff` | 15 / 15 | 39.6°C |

全局位仍全为 0，逐点方式取得了 49 个有效读数。缺失掩码 `0004` 对应第 1 组的测点 2，
[Hamoa 设备树](https://github.com/torvalds/linux/blob/master/arch/arm64/boot/dts/qcom/hamoa.dtsi#L9009)称之为 `cpu1-0-btm-thermal`。
末轮无 MMIO 或格式范围错误。峰值 43.6°C 指可用的读数。无法据此推定缺失点温度或风扇运行状态。
只保留了三轮中最后一轮的明细，无法确定缺失点是否固定。

`14fa313` 保留 50 个必测点。参考[上游读取路径](https://github.com/torvalds/linux/blob/master/drivers/thermal/qcom/tsens.c#L309)和
[关于采样更新窗口的说明](https://lkml.iu.edu/2604.3/11261.html)，每次都从同一状态字读取有效位和温度。
不使用缺少有效位的重复读数。首次读取全部测点，缺测时每隔约 1 毫秒重读尚无有效值的点，最多重读两次。
期间复核四组配置。每个窗口必须小于 5 毫秒，每次独立测温清空所有读数。缺测、过期、异常及达到 65°C 都会请求关机。
新增 `Thena TSENS-check` 每轮缺失掩码、窗口总读取数、耗时及超时标志。短测通过同样会请求关机，
请按最后的 `complete`、`invalid`、`sensor-loss`、`hot` 和设备相关状态区分结果。

NAS 和 MM1 的单元测试及两种模式各 33 个模拟情景通过，输出一致。以快照 390 的控制值和末轮掩码构建对照：
2,450 种模拟轮换组合可读齐，200 种持续缺失或异常均未放行。实际测点数据没有重放。
MM1 本地构建内核 SHA-256 为 `209f3af8c36d59c653eaf992e6c74a2c39c65c431c68d5f3004fb774eff765cd`。
成品关机和测温路径已静态核对。Windows 临时目录验证更新、重复执行和回退至 `1713d13`，
当时只读核对真实外置盘。未运行托管 CI。后续实机结果见下节。

请遵循[戴尔过热检查指引](https://www.dell.com/support/kbdoc/en-us/000130867/how-to-troubleshoot-a-overheating-shutdown-or-thermal-issue-on-a-dell-pc)。

#### 第 401 份快照与复位后输入

2026-12-28，机主在同一外置盘运行 `14fa313`，确认末段按过键盘并滑动触摸板。
Windows 日常使用时确认过风扇转动且有出风。外置引导期间没有风扇转速数据，
此前 Hello 阶段黑屏的原因仍未知。普通桌面实验继续暂停。

对原盘只读校验通过，快照序号 401，无 panic 标记。下列时间来自 XNU 日志，单位为秒。

| 时间 | 实机记录 |
|---|---|
| 2.497114 | 12/12 个核已启动 |
| 6.474453 和 6.533474 | 外置根头和日志区已验证 |
| 6.548722 | 开始 7 秒短测，PSCI 关机能力查询返回 0 |
| 6.664222 | 首轮 50 次读取覆盖全部 50 个点，95 微秒，缺失掩码均为零。四组最高值依次为 44.5、45.8、47.1、42.8°C |
| 6.786751 | GENI 可用，两个描述符核对通过，复位确认等待次数分别为 0、1。总共 8 次传输，无错误 |
| 13.551238 | `complete`，累计 88 轮采样（含重读），峰值 48.3°C，末次 47.9°C，键盘和触摸板均为 0 帧，丢弃 0 |

短测历时 7,002,516 微秒。首轮的四个全局 `trdy` 均为零，所有启用点的 `VALID` 均为一。
两设备的最大输入长度分别为 11、31 字节，HID 描述符中报告描述符长度分别为 96、676 字节。
此时只读了 HID 描述符和复位应答。仅凭 `hw=3` 无法确定是否触发输入中断。本轮没有注册 IOHID 设备。

`728ed42` 增加了受限的报告描述符读取，参考 [Windows 的设备枚举顺序](https://learn.microsoft.com/windows-hardware/drivers/hid/plug-and-play-support-and-power-management) 和
[Linux i2c-hid 的复位及厂商处理](https://github.com/torvalds/linux/blob/master/drivers/hid/i2c-hid/i2c-hid-core.c)。
仅在供应商、产品、长度、寄存器和应答均核对后才读取报告描述符，按 ID 统计输入位数。
QTEC 在复位确认后和核对报告后各补一次 HID 上电命令。ELAN 只收到复位前的上电命令。
每次上电后等待 60 毫秒并复查全部测点。[QTEC 的上游修复记录](https://lkml.iu.edu/2409.3/01834.html) 来自另一款戴尔设备，
本机在第 419 份快照验证了组合变更，未单独归因。未写入触摸板功能报告、风扇设置或固件配置。

以下为 `728ed42` 的历史测试方案。该次测试已经完成，无需重复。
短测提示是在 `INPUT NOW` 后按下并松开两次 Shift，再用单指在触摸板往返滑动约 2 秒。
结束时会请求关机。记录新快照的序号、温度、关机原因和以下两端汇总。

| 字段 | 含义 |
|---|---|
| `layout` | 是否读完报告描述符、两个 ID 的位数、上电次数和可用状态 |
| `polls / low / reads` | 成功读取中断电平、观测到低电平、成功取回输入数据的次数 |
| `idle / other / bad / reset` | 空闲、忽略的其他报告、非法报告、意外复位 |
| `frames / active` | 有效帧和其中含实际按键、物理点击或指针移动的帧数。单纯松开或建立首个触点不计为操作 |

仅汇总，不留按键、坐标或原始报告。按端口核对计数关系。
看到键盘和指针活动也仅说明读取、转换路径有进展。未验证桌面消息、风扇控制、长期散热或安装。

本地构建使用 MM1，未运行托管 CI。NAS 和 MM1 的 83 项检查输出一致，含 49 个短测、
33 个受限桌面生命周期模拟和一组单元测试。MM1 成品内核 SHA-256 为
`4089fc3a92a3b32d3c3fd48a9b800f2ff3db9563da0da734ae8ab669cbbdf836`。预链接映射完整，无缺失或桩替代。
静态检查确认关机指令和短测限制。Windows 在临时目录验证更新、容量不足拒绝、损坏拒绝和回退，
实盘只读预检通过，保留 `14fa313` 回退。其后机主安装并运行了 `728ed42`。

#### 第 419 份快照与限时图形验证

2026-12-28，原左侧中间 USB-C 直连硬盘盒，更新记录确认 `728ed42`。只读快照 CRC 正确，无 panic 标志。
外置根头和日志区在 XNU 第 6.468472、6.527375 秒通过。6.542599 秒启动短测，7.101086 秒出现
`INPUT NOW`，首次键盘、触摸板活动分别见于 7.571106、13.071442 秒。13.553756 秒以
`complete` 请求关机。总计 7.011157 秒，提示后只剩 6.452670 秒，触摸板首次活动距结束约 482 毫秒。

| 端口 | 轮询 | 低电平 | 读取 | 帧数 | 非中性帧 |
|---|---:|---:|---:|---:|---:|
| QTEC 键盘 | 571 | 52 | 52 | 52 | 35 |
| ELAN 触摸板 | 571 | 39 | 39 | 39 | 39 |

活动帧不能换算为击键次数。两端传输错误、异常复位和丢帧均为零。首轮 134 微秒取得 50/50 个测点，
累计 96 轮含重试，峰值和末值均为 40.8°C。短测预期为 `short=1 hid=0 sent=0/0`，无法证明系统界面可用。

`64d5aa9` 等待显示回调和外置盘、温度保护均就绪再启动一次输入工作线程。即使设备发布失败也保留底层计数。
`Thena UI` 约每两秒汇总，记录首次成功 GOP 拷贝和输入就绪时间。`active` 统计非中性帧，
`accepted` 统计其中成功交给 IOHID 的帧，`after` 是首次成功拷贝后的子集。`sent` 还包括中性报告。
参见 [IOHIDDevice 的报告处理](https://github.com/apple-oss-distributions/IOHIDFamily/blob/main/IOHIDFamily/IOHIDDevice.cpp)。
第一帧拷贝无法识别 Hello。需机主亲眼确认指针移动、实体点击和键盘响应。
发生高温或测点丢失时优先请求关机，不等待日志落盘。末行若是 `run`，关机原因未知。

以下为 `64d5aa9` 已完成的历史步骤。限定原外置盘，更新前验证当时菜单及两个回退版本，仅清理已授权且逐文件核对通过的
`12fbda9` 和 `1713d13`。本轮无需等待 `INPUT NOW`。看到 Hello 后先移动单指，在空白处试一次
实体按键，再按一次空格。若已进语言列表，可按上下键核对选中项。不完成设置。回到 Windows 后比对
序号高于 419 的新图形记录。保留 `728ed42` 菜单回退和 `14fa313` 文件。

MM1 本地构建内核 SHA-256 为 `2f5d9b705888838b54ea85ff46be7e5711611898ae0dfc106da95ec709201bbc`。
NAS 与 MM1 的 94 项模拟结果一致，含 49 个短测、44 个图形生命周期场景及一组单元测试。
两机各用 8 个并发写入线程核对 16,000 行。MM1 通过 334 项 IOHID 布局检查，保留 72 个原绑定，
预链接无缺失或桩替代。静态检查不提供可加载性和运行资格。Windows 临时目录验证清理、容量、
受损文件拒绝、可重复更新和回退，制作包时实盘仅作只读预检，之后由机主更新并完成三次启动，未运行托管 CI。

#### 第 536 份快照与显示更新

2026-12-28，机主在同一 USB-C 口使用 `64d5aa9`。三次启动里第一次进了界面，
内置触摸板可控指针，移动时大面积闪白。后两次跑码后电源灯熄灭。旧版发热黑屏后电源灯仍亮，
两类情况分开记录。机主已确认 Windows 日常工作有风扇出风，macOS 下的转速和控制仍未知。

Windows 只读核对两个交替槽，535 和 536 属于同一次启动。最后一个完整快照无 panic 标记。
下表时间以硬件检查开始为基准。窗口包括系统加载。

| 证据 | 机主提供的本次记录 |
| --- | --- |
| 外置根盘和日志 | 左侧中间口，152D:0583，两者通过，未见存储读写错误 |
| 键鼠 | 约 0.69 秒发布。两个端口均启动。各轮询 7326 次，无活动帧。这份记录无法判定第一次的键盘响应 |
| 图形 | WindowServer 启动一次，未见退出。60.343 秒记录首次 GOP 拷贝，可能是空白帧 |
| 末次状态 | 64.671 秒仍为 `run`，末次 59.8°C，已读峰值 64.6°C，未记录最终原因 |

`224ff56` 仅在本板构建的 GopFramebuffer 私有副本上应用补丁。
[原有显示路径](https://github.com/UniXNU/GopFramebuffer/blob/2bb3503f0d6206a14011abe5104448e82700f19d/NativeLegacyDisplay.cpp)
的 CPU 拷贝可能碰到 GPU 未完成写入。现在在主显示的 CPU 路径查询完成状态，未完成则保留请求等定时器重试。
BGRA 和 XR10 转换使用上次输出作比较，仅写变化的像素。清屏、取消或电源状态变化使缓存失效。
保留不支持的尺寸与缓存分配失败时的整帧拷贝路径。闪白的实际成因、写屏量和温度变化仍待硬件验证。
外置日志启动、监控开启且记录成功后，系统尝试打印 `Text pauses here` 并暂停普通跑码。后来实机录像未见此行。
USB 日志仍持续记录。遇到 panic 会恢复控制台输出。

- `Thena video` 记录整帧、局部、跳过、格式、等待次数和写屏字节。轮询次数不能直接换算成掉帧。
- `Thena guard` 记录测温检查、重试、达到 63°C 的次数、耗时至少 4 毫秒的次数和峰值点位。
- `Thena trail` 的编号为该轮首份快照序号。最多保留之前两轮的数字摘要。仅从经 CRC 校验且未截断的有效负载读取。
  `stop=1` 表示记录了到时限，`stop=0` 只说明进度。紧急关机不等待写盘，也没有新增扇区。

MM1 本地编译，内核 SHA-256 为 `b0c5a430d09df4487e689dbc70145991be2736eefd8780beb3a636e11a4e83c0`。无托管 CI。
NAS 和 MM1 均测试了队列等待、取消、历史摘要、BGRA 与 XR10。模拟在 2560×1596 画面移动
32×32 像素区块时由整帧 16,343,040 字节减至 8,192 字节，静止时为 0。真实桌面可能整帧变化。
Windows 验证了模拟更新、回退、受损文件拦截和实盘只读预检。其后机主更新并测试，结果见快照 578。

以下为 `224ff56` 的历史操作步骤。保留 `64d5aa9`、`728ed42` 和 `14fa313`。仅用配套更新工具核对原外置盘和菜单。
只在散热状态正常且充分冷却时由机主在场验证一次，禁止持续使用。见到暂停提示后等待系统加载。
若进入 Hello，静止约两秒，单指慢移、快移、停下，观察闪白出现和恢复时间。按一次空格，或在语言列表按方向键。
遇异常发热、黑屏无响应等情况立即停止。记录风扇与电源灯表现。回 Windows 后只读核对新快照，
连同机主观察分析，不凭序号单独判断版本。不要为补日志连续启动。

#### 第 578 份快照与两次自动断电

机主提供了 2026-12-28 的 Pocket 录像，并确认两次均自动断电、电源灯熄灭。
本机只读核对外置盘更新记录为 `224ff56`，最新两个槽 577、578 均通过 CRC，均属于第二轮。
第一轮只剩上轮摘要。录像和完整日志留在本机，不提交原始材料。

| 证据 | 第一轮 | 第二轮 |
| --- | --- | --- |
| 录像时间 | 开拍时已有跑码，约 00:07.37 黑屏 | 重新出现戴尔和 UniXNU 菜单，约 01:33.01 黑屏 |
| 屏幕末行 | `HID layout port=0` | 同一行 |
| 首份快照序号 | 537 | 558 |
| 末次已记录的保护计时 | 34.614 秒 | 34.617 秒 |
| 已记录峰值 | 61.4°C | 61.0°C |
| 首次 GOP 拷贝 | 未记录 | 未记录 |

旧版约两秒保存一次。两次落在同一个保存周期，不能据此断定断电时间只差 3 毫秒。
屏幕最后一行也无法定位后台卡点。第二轮已完成 port 1，键鼠两个事件驱动均已启动。
WindowServer 启动一次，随后成功打开多个显示连接。完整记录未见 GPU 同步等待、写屏、存储错误或 panic。
这轮未覆盖闪白路径。两次关机均无已确认终止原因。

第二轮最初 50 个测点齐全，用时 95 微秒。末次已记录 59.4°C，最高点为第 1 组第 2 点。
共完成 187 个检查，55 个用到第二轮，其中 1 个用到第三轮。最长耗时 2,335 微秒。
没有一次已提交检查达到 63°C 或 4 毫秒。末次 `run` 之后仍可能发生突升、采集失效或其他故障。

`b61b22c` 从这一现象出发，验证瞬时缺少 VALID 的影响。只有已启动的图形监控线程在遇到缺少
VALID 的状态字时，才对该点立即重读至多两次。仍然要求同一个有效字同时提供温度和 VALID。
[Linux 高通驱动](https://github.com/torvalds/linux/blob/master/drivers/thermal/qcom/tsens.c)
提供了连续读同一点的参考。本板不接受多次相同但缺少 VALID 的值。
保持每次最多三轮、5 毫秒完整采集、50 个有效点、低于 65°C 和约 120 秒时限。
如遇寄存器故障、高温或异常格式，继续停止。保留紧急关机不等待存储的行为。不改风扇和硬件阈值。

- `Thena pulse` 记录立即重读次数、恢复的读数、仍需下一轮的检查数、最大检查间隔、最新读数距记录的时间和最近两次有效峰值。
  检查间隔含正常的 200 毫秒等待。采集窗口只看 `Thena guard` 对应耗时。
- 约 28 至 46 秒及 54 至 74 秒，日志线程在正常两秒节拍内最多加三次写入，目标间隔约 500 毫秒。
  额外写入只尝试获取空闲总线。遇争用、失败或写入过慢，跳过本节拍内余下的额外写入。双槽格式和日志范围不变。
- 将后台继续加载的提示提前到枚举之前，避免仅凭屏幕判断启动停在键盘。保留原来的显示同步、部分写入与输入路径。

本地 MM1 构建，内核 SHA-256 为 `8426c7b9e590ee8c8fac6decd6fe17e2fff57feca721b18bcb664aacd834b7e9`。
无托管 CI。NAS 与 MM1 的 105 项模拟结果逐字节一致，含在 34.617 秒注入的瞬时失效、持续缺测、超时、高温与访问失败。
MM1 另外完成 13 项显示检查和写入线程测试。成品静态验证通过，未授予可加载性或运行资格。Windows 完成临时目录模拟更新与回退，
实盘当时仅只读预检。后续结果见第 622 份快照。

#### 第 622 份快照与读盘节奏试验

2026-12-28，机主确认 `b61b22c` 两次都停留在文字画面，随后自动断电，电源灯熄灭。Windows
更新记录确认活动菜单为 `b61b22c`，旧版 `14fa313` 已按授权移除。只读提取的日志文件
SHA-256 为 `b0c10bc6a6999ab53895e73f153d250b6fe8de76ca8c60570a805bd292e2ceb8`。
槽 621 和 622 分别有 144177、146520 个有效字节，CRC 均通过，都属于第二轮。第一轮来自跨次摘要。

| 起始序号 | 末次已提交计时 | 记录峰值 | 首次画面复制 | 结束记录 |
|---|---:|---:|---|---|
| 579 | 34.642 秒 | 64.2°C | 未见 | 未见时限标记 |
| 602 | 34.623 秒 | 64.2°C | 未见 | 仍为 run |

第二轮 GPU 自检返回 `st=0x0`，WindowServer 启动一次。它打开 IOSurfaceRoot 成功，
尝试打开 AGXAccelerator 类型 5 返回 `e00002c7`，随后类型 16711 打开成功。
只有类型 16711 计入本工具的 Metal 客户端打开次数。键鼠约在 724 毫秒内发布，各轮询
3889 次，未见活动帧。尚无画面复制或 GPU 等待记录，无法验证早前移动指针时的闪白。
187 次完整检查中有 2 次用到下一轮，无第三轮。监控期间 52 次快速重读全部取得有效值，
没有转入延迟重读。最大采集用时 1241 微秒，最大监控间隔 201139 微秒。最高点为第 1 组第 2 点
（编号从 0 开始），有 3 次检查达到 63°C，末两次分别为 59.8°C、58.6°C。
紧急保护不等 USB 落盘。快照中未见高温、缺测、到时或内核崩溃标记，不能用 34.6 秒推定断电瞬间或原因。

最后一组存储统计为 31521 次根镜像请求、623075328 字节。28512 次 BOT 读取的数据阶段
累计 19705938 微秒，未见根镜像错误或 Data 失败。累计传输时长不能当作 CPU 占用时间。
`595ebf7` 试验降低等待时的轮询频率。仅普通根镜像 READ(10) 的数据阶段在首次轮询
8 微秒后改用下列间隔，取当前和上一轮测量中的较高值。早期启动、短测和停止阶段维持原策略。

| 测温范围 | 请求的等待间隔 |
|---|---:|
| 低于 58°C | 125 微秒 |
| 58°C 至 61°C 以下 | 250 微秒 |
| 61°C 至 63°C 以下 | 500 微秒 |
| 63°C 及以上 | 1000 微秒 |

USB 的命令、状态、日志、写入和 ZAP 传输沿用原路径。保留传输超时、校验、保护阈值和测试时限。
两个重点时段的额外快照由专用日志线程排队，写入失败或单次含等待耗时达到 50 毫秒便跳过本节拍余下补写。
`Thena pace` 记录各档实际请求的等待次数和此前已成功提交的补写数。统计不包含正在写的快照。
等待计数不能证明实际降温。新的观察目标是能否越过上次末条记录、出现首帧或获得明确的结束证据。

MM1 本机构建 26C5035r，内核 SHA-256 为 `84f7e0646c0eeed39ed9b80135b086ab0dcf86b9b15c1520c5b1c0cbb4292ee6`。
未运行托管 CI。NAS 与 MM1 的 105 项模拟输出一致，均通过 `bash tests/dell-bot.sh`、
`bash tests/dell-bench.sh` 与 `python3 tests/yoga-worker.py`。MM1 还通过 32 项控制器模拟、
13 项显示场景和 334 项 IOHID 接口检查。静态映射完整，构建时尚无实机结果。实测见下节。

**当时的更新操作**。仅使用原外置 64 GB 硬盘盒直连左侧中间 USB-C。已核对 10 份 NAS 归档，
Windows 临时目录演练覆盖旧版逐文件校验、删除中断、菜单损坏、回退和重复更新。
实盘只读预检剩余 5664768 字节，新版完整载荷 304771072 字节，另留 1 MiB。
机主授权清理全部已知历史版本。工具先按需释放非活动文件，优先选择 `224ff56`。
新菜单和全部文件通过回读后清理其余旧文件，保留公共引导器、根镜像、日志和 ZAP。
Windows 包附带 `b61b22c` 的 8 个回滚文件。旧版有自动断电记录，不建议重复启动。

#### 第 736 份快照与画面处理时间

2026-12-28，机主在同一 64 GB 硬盘盒上完成 `595ebf7` 更新。Windows 记录确认菜单回读、
历史文件清理和当前版本校验通过。启动后可见图形界面，内置触摸板能移动指针，但明显停顿。
机主这次未见大面积闪白。之后机器自动断电，电源灯熄灭。风扇状态不确定。键盘效果待核对。

两个日志槽 735 和 736 的 CRC 均有效。下列数据来自本轮首序号 623 的最新快照 736。
时间零点为硬件检查开始。首次写屏和肉眼看到 Hello 可以相隔较久。

| 记录 | 本机结果 |
| --- | --- |
| 图形 | WindowServer 启动 1 次，Metal 客户端打开 1 次。首个成功 GOP 传输在 52.353 秒，末次状态为 113.177 秒，尚在运行 |
| 输入 | 两端各轮询 12953 次。触摸板活动 822 次，IOHID 接收 822 次，其中 639 次在首个传输之后。键盘活动 0 次，丢弃 0 次 |
| 画面 | XR10 映射 294 次，整帧 1 次、局部 220 次、内容未变 73 次。写入 47926488 字节，等待重查 154290 次，显示错误计数为 0 |
| 活动较多的区间 | 77.037 至 85.067 秒，触摸板活动增加 457 次，处理画面增加 41 次，其中 40 次内容有变，等待重查增加 31292 次 |
| 测温 | 峰值与末次 63.8°C，峰值在第 0 组第 4 点。578 次检查中有 15 次达 63°C，最长采集 1242 微秒，最长间隔 201172 微秒。169 次原地重读均恢复 |
| 存储 | 四档暂停请求次数依次为 213348、12044、2332、337。此前已有 54 次补写成功。最后一份可见的根镜像统计为 45106 次、883220480 字节，未报告根读取错误或 Data 失败 |

这段时间内平均每秒处理 5.11 次画面。活动计数、处理次数和实际刷新率是不同的量。
等候计数无法换算成丢帧或延迟。控制台交接后早期日志可能停止更新，以独立日志线程的数据为准。
快照没有 panic 标志或明确的高温、测温失败、到时关机行。末条记录距时限约 6.82 秒，
紧急关机不会等待写盘。现有证据无法确定实际断电时刻、原因或风扇状态。

**画面试验 `3a5926d`**。沿用 `595ebf7` 的 USB 等待、输入、65°C、50 个测点、
最多三轮与 5 毫秒窗口、约 200 毫秒监测间隔和 120 秒总时限。无 EC、风扇或频率调整。
仍等到提交时捕获的 GPU 队列目标完成。前 1 毫秒每次请求 200 微秒后重查，
其后依次请求 500、1250 和 2000 微秒，分界点是 5 和 20 毫秒。
XR10 只维护紧密排列的可见彩色平面。保留原始像素副本，比对 16 个像素后仅转换可见颜色变化的部分。
首次、切换格式或电源状态变化时重新刷全屏。固件继续负责显示输出。

新增 `Thena render` 行将两次查询之间的时间按前一次结果分类。分别记录锁暂不可用、
GPU 工作尚未完成、其他未就绪，以及映射与缓存维护、比较与写屏的耗时。分类包含调度时间，
计数单位为微秒。仅统计同一请求的连续采样。未完成的请求可能尚未计入总等待。
除原有两个较密集的采样时段外，日志线程在第 108 至 120 秒也尝试每 0.5 秒补写。
不要求温控线程等待 USB。读取工具可选取本轮触摸板活动最多的 7.5 至 8.5 秒窗口。

MM1 本地构建 26C5035r，内核 SHA-256 为 `b070455be4bd4c3e12f7737fa5cecb8f0b1ee08e0e5459fde2f2cdafebda032c`。
NAS 和 MM1 的 14 项显示、105 项生命周期、5 项 USB 传输和日志线程测试通过。
MM1 另通过 32 项控制器场景、334 项 IOHID 接口检查及 30 项内核静态检查。
映射完整，无缺失项或桩，报告仍为 `loadable=false`、`runtime_qualified=false`。
MM1 普通内存中以 2560 × 1596 XR10 做 41 组交替顺序对照，模拟指针每步写入 8192 字节，
输出逐像素一致，处理时间中位数由 1777.9 降至 427.8 微秒。此数据不含映射、GPU 和物理写屏。
模拟 200 毫秒等待时重试 115 次，固定间隔估算 1000 次。未运行托管 CI。实机观察见下文。

#### 第 870 份快照与语言页实测

机主用 `3a5926d` 进入语言选择页，内置上下键生效。单指移动有改善，全程仍有延迟。
机主没有感觉异常发热，风扇情况不确定。本次未确认是否闪白。
左侧中间 USB-C 直连原硬盘盒，菜单和八个回退文件通过更新工具校验。
第 869 和 870 份快照校验通过，起点都是 737。末次记录 120.106 秒，标志为到达实验时限。
这是驱动请求停止的原因，未记录电源灯熄灭时刻。早前几次提前断电的原因仍待查。
612 次检查峰值 59.4°C，末两次 53.8°C。3 次需要重试，其中 2 次到第三轮。
最长采集 2390 微秒，最大监测间隔 201181 微秒，未触及 65°C。没有风扇转速证据。
末条存储统计为读取根镜像 45187 次，共 879677440 字节，错误和失败均为零。

键鼠在 734 毫秒内发布。首次 GOP 拷贝出现在 60.503 秒，不能据此定位可见画面或页面切换。
内置键盘和触摸板各轮询 13191 次，65 和 3230 份报告全部受理。
首次拷贝后分别有 14 和 1909 次有效活动。无拒收或丢弃。没有记录按键内容和坐标。

- 画面处理 1505 次，全屏 1、部分 1477、无变化 27。写入 195049160 字节，未记拷贝故障。
  同时采到 1506 次 XR10 映射。12381 次延后检查中，759 次查询正忙，11622 次 GPU 未完成。
  画面计数和时间分别采样，不能把延后检查或一帧的在途差额算成丢帧。
- 取触摸板最活跃的约 8 秒，68.961 到 77.022 秒有 747 次有效活动，302 次处理均有变化，
  平均每秒 37.46 次。上版对应窗口 457 次活动、41 次处理，平均每秒 5.11 次。
  两次手势与画面内容并不相同。这里无法测量面板刷新率或端到端延迟。
- 新窗口内映射与缓存维护合计 2.202 秒，比较与写屏 0.289 秒，等待 0.064 秒。
  69.466 到 73.511 秒，413 次轮询有 412 次低电平并读到有效活动。可能缺少轮询余量。
- 79.027 到 95.086 秒只处理了 91 次，写入 155122132 字节。
  83.040 到 87.058 秒累计等待约 2.835 秒，其中 GPU 未完成约 2.498 秒，查询忙约 0.337 秒，含调度开销。
  87.058 到 91.072 秒共处理 20 次，写入 105764308 字节，比较和写屏耗时约 2.283 秒。
  后一段未记录触摸板活动。不能将它直接认定为移动指针或进入语言页的时刻。

**指针延迟试验 `8e97d4c`**。首次拷贝后受理有效触摸板活动时，最多连续三次把休眠从
8 毫秒缩至 4 毫秒，继续活动可续期。最近两次有效温度均需低于 61°C，最近一次不能超过
400 毫秒。空闲后自动恢复，仍由低电平门控读取。总线命令、解码和键盘报告格式保持原样。
`Thena padtime` 统计短休眠次数，以及每组首次受理活动到下一次画面内容变化并完成写入的
间隔、峰值和 33、66 毫秒分档。活动可合并，动画也可能触发配对。无法确认该画面包含指针。

对布局紧密的 XR10 加 A8 表面，驱动最多保留三个已验证只读映射的额外引用，每个不超过
24 MiB。每帧仍向 IOKit 申请映射，检查长度并维护缓存。保留目标完成检查和写屏屏障。
首轮映射失败时可释放保留引用再试一次。清屏、取消、错误或停止时清理，电源代次改变或
空闲超过一秒时于下次请求清理。`Thena views` 分列共享、增加、淘汰和绕过次数，记录
打开映射、缓存维护、关闭及写入至少 1 MiB 的耗时。两项调整同时启用，单次试验无法分离收益。

MM1 本地构建 26C5035r，内核 SHA-256 为 `2de6f3d994af2238099bb640bb651833020b17b49ba9ebab6312181824cc1178`。
NAS 与 MM1 的 16 项显示、105 项生命周期、5 项 USB 传输及日志线程测试通过。
MM1 另通过 32 项控制器场景、334 项 IOHID 接口检查和 33 项内核静态检查。
模拟三块表面交替使用 21 次，只需构造三个映射，仍执行 21 次映射申请和缓存维护。
实机共享率与延迟统计见下文。构建报告仍为 `loadable=false`、`runtime_qualified=false`。

#### 第 987 份快照与初始化时间

机主于 2026-12-29（北京时间）反馈，`8e97d4c` 到达语言或地区选择，随后自动关机，电源灯灭。
没有感觉异常发热，风扇情况不确定。先前的关机和本次不能归为同一原因。
Windows 更新记录核对到 `8e97d4c`。原 JMicron 直连左侧中间 USB-C，端口 2。
986 和 987 两个槽的 CRC 均有效，起点都是 871，panic 标志为 0。

- 987 最后仍是运行中，111.716 秒。首次成功 GOP 拷贝在 52.980 秒，之后仅记录了
  58.736 秒，画面可交互时间可能更短。旧时限 120 秒包含启动。当前证据没有录到
  `deadline`、`hot` 或 `sensor-loss`。紧急关机不等 USB 写盘，不能以末条状态推算实际断电时间。
- 571 次检查中有 6 次达到 63°C，峰值 64.2°C 在第 1 组第 8 点。最近两次先后为
  63.8°C、61.0°C。最大检查间隔 201169 微秒，最长采集 1253 微秒。没有读到风扇转速。
- 首次拷贝后 7 次有效键盘活动和 913 次有效触摸板活动，拒收及丢弃均为 0。
  540 次映射复用 531 次。89.098 至 97.130 秒有 674 次触摸板活动，处理 44 次画面，
  其中 40 次有变化。总等待 7.765 秒，其中等待 GPU 完成约 7.234 秒，查询忙约 0.563 秒。
  两组时间独立采样，分项有跨窗口的区间。47 组输入到后续变化中 44 组至少 66 毫秒。
  不能将这些数据解释成面板刷新率、实际光标响应时间或某个页面的准确出现时刻。
- 末条存储报告为读取根镜像 45352 次，847384576 字节，Data 读 1646 次、写 4536 次，
  未报告错误。驱动明确打印 `journal enabled=0 next=1` 和 `durable=0`。
  这个版本使用内存覆盖层，报告的写入次数不能证明外置盘已保存任何初始化设置。

#### 外置 Data 和分开计时的试验 691d9f9

引导等待最多 180 秒。首次成功的 GOP 拷贝发生在该窗口内才开始 900 秒操作计时。
重复画面、键鼠活动和电源代次变化都不能续期。开头的画面可能是过渡画面。
前后合计最多约 18 分钟，保护线程的轮询和调度会带来小的计时差。
50 个测点仍须在 5 毫秒内有效且全部低于 65°C，最多三轮，监控周期约 200 毫秒。
温度或采样异常继续立即请求关机，不等待磁盘。没有修改 EC、频率寄存器或风扇。

对固件 GOP 的普通 60 Hz 软件计时器，设置 2、3、4、6、12 分频，对应最高约
30、20、15、10、5 次每秒。按最新整轮最高温度在 55、58、60、62°C 进入下一档，
降到当前边界以下至少 2°C 并连续五次满足条件才逐档恢复。缺少新读数时采取最慢档。
保留 GPU 完成检查和物理写屏屏障。此处调整系统请求新画面的节奏，面板仍由固件负责。
可能牺牲流畅度，实际温度变化须实测。`Thena setup` 记录预计到期点、当前及最高档位和计数。

持久化版启用设备端已有的 Data 追加记录功能。原 exFAT 上使用独立连续的 4 GiB 文件，
首尾各一个 4096 字节的标记。只对匹配原布局的 USB 存储启用，避开根镜像、ZAP 和日志
占用的所有簇。Windows 工具在切换前检查实际分配、物理回读、菜单和回退文件。初始
Data 种子保持一致。内核依次校验已提交的记录与种子，先同步内容，再提交记录头。
损坏或身份不符时停止，不能默认为空卷。空间不会自动回收，内存覆盖层上限仍为 2 GiB。
`Thena data` 的模式 0 表示尚未打开，1 为临时，2 为已打开追加记录，3 为失败。
`opened` 和 `next` 是启动回放后及当前的下一个空块编号。新文件初值为 1。
跨启动恢复须在后一次引导观察到模式 2、回放位置推进并与实际保留的设置相符。

MM1 本地构建 26C5035r。内核 SHA-256 为 `9e227c1f16fe3c783df863c3033cdd42b577c15fdb70e9cd595428c8beba04b3`。
NAS 与 MM1 分别通过 114 项生命周期及相关检查、17 项显示测试、5 项 USB 传输场景、
日志线程和存储恢复测试，两端五份输出一致。MM1 另通过 32 个控制器场景、334 项 HID
布局检查与 37 项内核静态检查。映射完整，无缺失项或桩，构建报告仍为
`loadable=false`、`runtime_qualified=false`。未运行 GitHub Actions。
Windows 使用本机临时目录中的真实 4 GiB 文件及模拟设备地址完成写入和回退演练。
实盘只读预检时 EFI 可用 1224613888 字节，数据卷可用 42225762304 字节。无需清理旧版。

#### 第 1110 份快照和画面提交试验 d305380

2026 年 12 月 29 日，机主对 `691d9f9 Setup` 的观察为进入语言或国家与地区选择后自动断电，
电源灯灭，未感觉异常发热。风扇情况不明。Windows 更新回执、菜单摘要和原盘身份相符。
快照 1109、1110 来自同一次引导，起始号 988，CRC 均通过，没有 panic 标记。
本轮只见一次 WindowServer 启动，未记录退出。末条状态为 `run`，没有保存到时限、
过温或测温失效的终止标记。断电后的机身感受和最后一份快照都无法确定停止原因。

| 记录 | 读数 | 能确定的范围 |
| --- | --- | --- |
| 引导计时 | 首次 GOP 拷贝 61.106 秒，末条 114.205 秒，预计结束点 961.106 秒 | 两者相距 53.099 秒，末条距时限仍有 846.901 秒。可操作时间可能更短 |
| 测温 | 成功检查 583 次，最高 61.8°C，组 2 测点 6，最近两次 59.4 和 60.2°C | 没有记录到 63°C。194 次原地重读全部恢复，最长采集 1299 微秒，最大间隔 201184 微秒 |
| 持久化 | 模式 2，打开位置 1，末位置 344282 | Windows 独立只读复核了 27992 条连续提交，载荷 1295519744 字节，可追加空间 2884784128 字节。未验证跨启动恢复到哪一页 |
| 输入 | 首次拷贝后键盘 7、触摸板 609 份活动报告，无拒收或丢弃 | 35 组活动到后续画面写入平均 184.33 毫秒，其中 33 组至少 66 毫秒。无法由此推算实际指针延迟 |
| 显示 | 532 次 XR10 处理，1 次全屏、403 次局部、128 次相同，复用 524 次映射 | 89.047 至 97.095 秒有 425 份触摸板报告，44 次处理，41 次改变画面。整个采样期内 GPU 待完成的轮询间隔合计 14.602 秒 |

旧版在运行中五次调低刷新档，最深到第 3 档，但可选的软件同步计时器累计回调为零。
最后约 1.017 秒没有新增键盘或触摸板活动报告，XR10 处理次数从 491 增至 532。
这说明旧版的计时器无法限制这条提交路径。尚无证据将显示负载认定为断电原因。

`d305380` 在受支持的 GOP 显示路径中直接控制队首提交。等待期间沿用首个 GPU 完成目标，
定时回调会重新核对队首、设备和供电代次。保留完成检查与取消路径，避免在工作循环里睡眠。
仅对满足条件的 60 Hz 软件刷新属性提示约 30 Hz。没有设置面板频率。沿用上述温度分档，
收到有效键鼠活动后的 400 毫秒内目标上限约为每秒 30、20、15、10、5 次，空闲时约为
15、12、8、5、5 次。缺少新采样时采用 200 毫秒间隔。限速可能增加画面或指针延迟。

`Thena submit` 记录队列放行、其中延后次数、计时器错误、属性调整、最近目标间隔及累计、
最长延后时间。放行次数与实际屏幕帧数分开解读。`Thena heat` 记录运行监测阶段四组峰值、
达到 60 和 62°C 的检查次数以及相邻最高温度最大升幅。缩短快照间隔的时段覆盖第 108 至 140 秒。
温度或采样异常仍会直接请求关机，不等待日志落盘。时限、50 个测点、5 毫秒采集上限、
65°C 停止阈值均保留。未接管风扇，仍可能在关机前丢失最后的事件。

MM1 已完成 26C5035r 本地构建。内核 SHA-256 为
`eaba3cf03329781c4dffdfe26c36777bdbde8902e4eee90e9b80f7b2c0682b3a`。
NAS 和 MM1 五组回归输出逐字节一致，覆盖测温与生命周期、显示、USB 传输、日志和 Data。
MM1 对实际内核执行 41 项静态检查，实际引导解析器验证四个菜单及损坏样例。映射完整，
构建报告仍标注 `loadable=false`、`runtime_qualified=false`。本轮未调用 GitHub Actions。
Windows 本机模拟测试覆盖复用现有记录、切换、回退及损坏拒绝。原盘只读预检时外置 EFI
可用 919834624 字节，新文件约需 291 MiB，无需移除旧版。实机启动与持续运行待验证。

**历史测试步骤（仅适用于 `d305380` 与快照 1110 对应的外置盘）**

1. 原硬盘盒直连左侧中间 USB-C，等待更新回执确认选中 `d305380` 及现有 Data。保留旧版。
2. 充分冷却、确认 Windows 下风扇和出风正常后，从 F12 选择该外置盘，核对
   `Dell 7455 USB-C d305380 Setup`。使用单独的本地测试账户和密码，勿迁移资料或登录个人账号。
   外置 Data 无额外加密。若异常发热、异味、设备无响应或黑屏且电源灯仍亮，立即停测。
3. 留意是否保留上次的选择，以及能否越过语言和地区页。能操作时请在时限前从系统菜单关机。
   不连续重试。回 Windows 后检查新起始号是否大于 1110，记录实际最后画面和电源灯。
4. 对照 `Thena data` 模式 2 与启动时位置 344282、`Thena submit` 的放行和延后计数、
   `Thena heat` 和终止状态。回退到 `691d9f9 Setup` 复用同一份 Data，切换内核不会回滚设置。
   临时版不加载 Data。若发现记录损坏，停测并保留原文件。勿改内置盘和 Windows 启动项。

#### Snapshot 1394 verification, 80 C guard and active SoC Tj EC feed

Hardware: `3420c4f` verified on Latitude 7455 in Snapshot 1394 (2026-12-30).
The 16-block Data journal prefetch and 120 s readiness gate replayed 27,992
records (344,281 blocks) in 54,835 ms with 21,518 reads (`rc=0`). `NativeUfs`
released `SystemOS`, `App` and `OS` after 54,879 ms, all three signed root
volumes mounted within 0.31 s, `launchd` (`pid 1`) started at 62.647 s, and
88 new journal records were durably committed through `NextBlock=344815`.

During `launchd` startup (69.8..73.4 s), 87 daemons woke all 12 Oryon cores up
to 3418 MHz on a warm boot (initial 50.7 C, reaching 60.6 C at 73.41 s before
crossing the conservative 65.0 C single-sample cutoff below Dell's BIOS
`TZ98._AC0 = 65.85 C` fan start trip point, with desktop log flush skipped).

Commit `099c7a2` raised the desktop thermal backstop to 80.0 C sustained across
three consecutive 200 ms checks (600 ms, immediate pre-desktop) and 85.0 C
immediate, keeping the 5 ms 50-point TSENS acquisition window and flushing the
bounded USB boot log (`yoga_bootlog_critical`) on thermal and sensor-loss stops
to improve the chance of recording a shutdown reason.

In `099c7a2`, Setup and Temporary enable the priority-20 QUP0 SE5 (`0x00b94000`,
slave `0x3b`) worker by default at bench startup (`7.1 s`): it verifies GPIO
20/21 (`func 1`) and 19.2 MHz TCXO unity parent, proactively votes `0x83c0` and
programs DSDT `I2C6.CLKD` (`0x71 / 0xa02c1a`, 7/26/10/11) and `4x8` polled FIFO
packing when uninitialized by UEFI, feeds real TSENS `SoC Tj` only via `STMP`
channel `0x01` (`{0xFB, 0x20, 0x01, 0x02, lo, hi}`, clamped `20.0..105.0 C`,
never fabricating board channels `0x02..0x08`), and reads `RFAN(0)` (`{0xFB,
0x22, 0x00}` + 3-byte repeated-start read, decoding `uint16_t((rx[2]<<8)|rx[1])`
with `0xFFFF` treated as non-fatal stopped/sentinel) at 1 Hz. `Observe`
(`thena-rfan=1`) runs the same SE5 worker in read-only `RFAN(0)` mode without
`STMP` writes; `thena-ec=0` disables all SE5 access.

DSDT 0x1b5 contains FNTR 0x0705, SDFE=0x88, PSUB=CRD08380. FAN1 is exposed,
FAN2 disabled. TZ98 initializes TAC0 to 3390 decikelvin (65.85 C) on its
first matching _STA path and allows later changes. This does not establish
autonomous fan behavior. TZ39..41 have disabled _STA paths, TZ42..45 were
references only in this dump. TZ71..77 set channels 02..08, and SYNB=0x0a
disables TZ77. FECI passes Arg3 through function FF01 to STMP. Channel 01 for
SoC Tj is plausible but Arg3[1] is supplied externally. RFAN at 0x35583 has
no AML caller here. EF02 arguments 0x11/0x12 belong to a separate path.

Observe accepts a quiet polling controller even when M_IRQ_EN is zero.
The 0x2b20e I2C6.CLKD entry specifies 7/26/10/11 (div/cycle/high/low).
The Linux 19.2 MHz profile uses 7/26/10/12. The accepted 8/24/7/10 and
8/24/7/12 candidates are unverified on SE5. Snapshot 1313 reports SE0
2/24/7/10. That 400 kHz profile is rejected. FIFO depths above 64 block.
IRQ 0x08000081 is a normal receive completion in the SE0 traces. During
STOP_STRETCH only the master completion and TX drain gate the repeated
start. Status bit 12 indicates secondary activity. It cannot establish
the electrical SCL level. Recovery uses bounded master cancel then abort
only with an active matching command and no evidence of overrun. A failed
recovery disables further observations. Neither a successful register
check nor the host simulations prove physical bus release or fan operation.
Three successive busy checks disable the worker. A transient busy check
defers the init row. The stop row records the reason and command controls
(4 cancel, 2 abort, 6 both). This path never changes the thermal policy.

#### Snapshot 1597 verification, post-replay Adreno/AGX bringup and SE5 RX IRQ handling

Hardware: `099c7a2` verified on Latitude 7455 in Snapshot 1597 (2026-12-30).
With the revised desktop thermal guard, the 73.5 s shutdown seen in Snapshot
1394 did not recur in this run. Across the full 180.1 s boot
with `launchd` and `mdworker_shared` driving all 12 Oryon cores to 3.42 GHz and
committing 6,177 new Data journal records (`CommittedRecords=34257`,
`NextBlock=388977`), TSENS peaked at `72.5 C` (`69.5/69.9/72.5/61.4 C`), settled
around `65.8..66.6 C`, and durably committed `Thena deadline` with zero missed
log saves. On real silicon QUP0 SE5 (`0x00b94000`, `pins=7/7`, `vote=0x8102afd0`,
`s5=0x4000`, `parent=0x100001`, `proto=0x303`, `clk=0x71`, `scl=0xa02c1a`,
`en=0x33c0007e`, `e1c=0`, `depth=16/32`, `4x8`), the first `STMP(0x01, 459)`
(`45.9 C`) write succeeded (`stmp_ok=1, stmp_err=0`).

Two issues blocked visible GUI entry and continuous 1 Hz EC updates in Snapshot
1597. Commit `f0a798f` addressed both issues, as recorded in Snapshot 1807.

1. **Post-replay Adreno X1-85 / `AGXAccelerator` readiness gate**:
   `yogaSampleReport()` previously invoked `yoga_gpu_cx_probe()` only at
   `current == 2` (`11.36 s`). When persistent Data replay runs (`54.96 s`,
   finishing at `62.44 s`), `YogaAdrenoPlatform` (`yogaGpuReadyForProbe`),
   `IOSurfaceRoot` and `NativeLegacyDisplay` (`IOMobileFramebuffer`) attach at
   `62.45 s`, so `current == 2` returned early and never retried, leaving
   `AGXAccelerator` unpublished (`WindowServer` timed out every 30.4 s with
   `SIGABRT`). `yoga_gpu_cx_probe()` now returns `bool` gated on
   `yogaGpuReadyForProbe`, `IOSurfaceRoot` and `IOMobileFramebuffer`, and
   `yogaSampleReport()` retries on each tick from `report >= 2` until bringup
   runs once (`~63.37 s` after persistent Data replay, 25 s before
   `WindowServer` queries `AGXAccelerator`).
2. **QUP0 SE5 RX completion status & non-destructive `RFAN(0)` handling**:
   After `RFAN(0)`'s 3-byte read completed (`state=0`, FIFOs empty,
   `controls=0`), `DellEc.h` required `SE_GENI_M_IRQ_STATUS (0x610) == 0` and
   omitted bit 31 from `0x618` `clearable`, stopping with `reason=unclean
   irq=8000081`. `DellEc.h` now includes bit 31 (`0x80000000`) in `clearable`,
   permits benign idle RX status bits (`0x88000080`: `M_SEC_IRQ |
   M_RX_FIFO_LAST | M_RX_IRQ`) once `M_CMD_DONE` and all error/control bits are
   clear and both sequencers/FIFOs are idle, bounds 3-byte FIFO unpacking like
   SE0 `DellGeni.h` when `RX_LAST` tail metadata is zero, and degrades any
   idle-bus `RFAN(0)` failure in `Active` mode to `Invalid` so `STMP(0x01)`
   temperature updates continue uninterrupted.

#### Snapshot 1807 GUI milestone, multi-channel EC fan control and DiskArbitration popup suppression

Hardware: `f0a798f` verified on Latitude 7455 in Snapshot 1807 (2026-12-30).
Persistent Data replay loaded 34,257 records (`485,841` blocks) in `55.64 s`
(`rc=0`), post-replay `yoga_gpu_cx_probe()` brought up Adreno X1-85 at `63.16 s`,
`AGXAccelerator` (`YogaAGXAcceleratorG16X`) attached at `67.35 s`, and
`WindowServer` + macOS `Language Chooser` rendered `2,556` XR10 frames with `0`
WindowServer exits, `18` keyboard events, `954` precision touchpad frames and
`21,650` new durable `Setup Data` commits (`NextBlock=502142`).

Commit `8dc27b3` addresses two observations from Snapshot 1807. Both changes
still need a hardware test.

1. **Multi-channel `STMP` (`0x01..0x07`) thermal feed for physical `FAN1` spin-up**:
   In Snapshot 1807, QUP0 SE5 (`I2C6`, `0x00b94000`, slave `0x3b`) completed
   `211/211` `STMP(0x01)` writes (`0` errors) and `211/211` `RFAN(0)` reads, yet
   `RFAN(0)` returned `0xFFFF` (no valid RPM reading) and the owner observed no fan spin before
   TSENS hit the `80.0 C` 3-strike cutoff (`84.8 C`). Disassembly of Dell/Qualcomm
   `qcpep8380.sys` (`0x4851cc..0x4852d4` and `0x1ac554..0x19fb48`) and BIOS 2.17.0
   DSDT (`SYNB=0x0A`) showed that all six board/heatsink NTC thermistors
   (`SYS_THERM1..6`, PMIC SID 1 ADC channels `0x4a, 0x4b, 0x44..0x47`) connect to
   Qualcomm PMIC `ADC1`, not the EC; Windows feeds seven active `STMP` channels in
   signed `0.1 C` (`FECI` `0x01` plus `TZ71..TZ76` `0x02..0x07`, while `TZ77`
   `0x08` is absent on non-WWAN `SYNB=0x0A`). Missing auxiliary updates may
   explain the fan behavior. `DellEc.h` and `DellBench.cpp` send TSENS
   `SoC Tj` on `0x01` (`20.0..105.0 C`). For `0x02..0x07`, `boardTempDC()`
   estimates a common value from that reading (`25.0..72.0 C`). The driver
   has no direct board thermistor readings. It sends updates at 1 Hz with `1 ms` inter-frame
   spacing and per-aux-channel 3-NACK isolation (`auxDisabledMask`).
2. **`NativeRamBlock` `Internal` protocol metadata and `autodiskmount=false` on virtual boot disks**:
   After selecting a language in `Language Chooser` (`gDAConsoleUser != NULL`),
   `diskarbitrationd` displayed an unreadable/unrepairable disk format prompt:
   `NativeRamBlock` (`disk0` -> `disk4s1` `Data`) lacked
   `kIOPropertyProtocolCharacteristicsKey` (`Internal` / `Virtual Interface`),
   and neither `NativeRamBlock` nor `NativeUfsBlock` set `"autodiskmount" =
   kOSBooleanFalse`, causing `diskarbitrationd` to run `fsck_apfs` against
   already-mounted R/W `Data` and `Yoga ISC` volumes (`exit 65` ->
   `kDADiskStateRequireRepair`). `scripts/build-yoga-usb-storage.py` now publishes
   `Internal` + `Virtual Interface` protocol characteristics and
   `"autodiskmount" = kOSBooleanFalse` on both `NativeRamBlock` and
   `NativeUfsBlock` before `registerService()`. Verify that all seven APFS
   volumes still mount and that the repair dialog no longer appears.

MM1 built `8dc27b3` for `26C5035r` on 2026-12-30. The archived manifest and
ESP ZIP passed `shasum -a 256 -c SHA256SUMS`. All 12 files in the manifest
matched the archived sizes and digests. The prelink report records
`mapping_complete=true`, `loadable=false` and `runtime_qualified=false`.
The local ZIP SHA-256 is `8c309d366e3a34413097d13e67065debabed859c35d72a40ab90540abe7500cc`.

#### 初次准备外置介质

1. 同一块 USB 盘：**exFAT 数据分区 + FAT32 ESP**（512 字节逻辑扇区、GPT）。
2. 从 26C5035r IPSW 解出三个窗口镜像放到 exFAT 分区：`plain/141-22233-021.dmg`（OS）、
   `plain/141-22145-021.dmg`（SystemOS）、`restore/141-22106-021.dmg`（App），并准备对应 root pins。
3. `python3 tools/build-usb-root.py` 生成 `root-windows.img` 与 `usb-media-layout.json`（要求连续 extent）。
4. Windows PowerShell：`.\deploy-usb.ps1 -Bundle <esp.zip> -DataDrive <盘符> -EspId <ESP 分区 GUID> -Revision <提交短哈希>`，
   脚本会校验 exFAT/FAT32 归属、连续 extent、逐文件回读哈希后才切换菜单。
5. 结果与日志回传方式同阶段 A。

> 该阶段的每一步都有脚本内自校验（卷身份、GUID、连续块、读回校验）。任何校验拒绝都不是 bug，
> 是防止写错盘；把报错原文发 issue 即可。

## 设备信息采集指南 / Device information collection guide

以下按**优先级**列出我们需要的材料。原则：**任何人在自己机器上合法采集、非公开的固件只走私密渠道，公开 issue 里只发哈希与日志。**

### P0 - 固件备份（Windows 还在的话，装 Linux 前务必做）

Qualcomm 板级固件只随 Windows 驱动发行，仓库不分发。需要从 **Latitude 7455 自己的**
`C:\Windows\System32\DriverStore\FileRepository` 提取（整目录拷贝到 U 盘即可，约几百 MB），然后：

```bash
# 在任意 Linux/x86 机器上
sudo apt install qcom-firmware-extract   # 或从 Ubuntu Concept PPA 获得 v20
# v20 有两个已知 bug，先打这两个补丁（各一行）：
#   LP#2171350: -d 模式先查分区再查搜索路径 → 调换 if 条件
#   LP#2171351: 文件清单缺 qcvss8380.mbn → 清单里补一行（不存在的文件会被跳过）
qcom-firmware-extract -d /path/to/FileRepository_backup
```

产出目录中我们需要（**不要上传到公开渠道**，见文末提交方式）：

| 文件 | 用途 | 消费方 |
| --- | --- | --- |
| `qcom/x1e80100/dell/latitude-7455/qcdxkmsuc8380.mbn` | GPU ZAP 固件 | Stage 3 GPU |
| `qcom/x1e80100/dell/latitude-7455/qcadsp8380.mbn` + `adsp_dtbs.elf` | ADSP 音频拓扑 | Stage 5 音频 |
| `qcom/x1e80100/dell/latitude-7455/qccdsp8380.mbn` + `cdsp_dtbs.elf` | CDSP | 后续 |
| `qcom/x1e80100/dell/latitude-7455/qcvss8380.mbn` | Iris 视频解码 | 后续 |

同时在 [proprietary-files.txt](proprietary-files.txt) 里记录每个文件的 SHA-256（这个可以公开）。

### P0 - Linux 侧基准 dump（U 盘启动 Ubuntu 26.10 ARM64 即可）

参考 [mcclory 的实测帖](https://discourse.ubuntu.com/t/latitude-7455-on-26-10-built-it-twice-used-it-for-a-week-heres-whats-left/89825)装好 Concept 内核后，跑：

```bash
# 设备树与已加载驱动快照
sudo dtc -I fs -O dts /sys/firmware/devicetree/base > my-latitude-7455.dts
lsmod > loaded-modules.txt
sudo dmesg > dmesg-boot.txt          # 开机后立刻执行，含 ath12k/音频/面板枚举
sudo lspci -nnvv > lspci.txt         # WCN7850: 17cb:1107
sudo lsusb -v > lsusb.txt 2>&1

# 屏幕面板 EDID
for c in /sys/class/drm/card*-*; do
  cat "$c/edid" | edid-decode > "edid-$(basename $c).txt" 2>&1
done

# 键盘/触控板 HID 报告描述符（后续输入驱动必需）
for d in /sys/bus/i2c/devices/*/; do
  echo "== $d" >> i2c-hid.txt; ls -la "$d" >> i2c-hid.txt
done
sudo hexdump -C /sys/bus/hid/drivers/i2c-hid/*/report_descriptor >> i2c-hid.txt 2>/dev/null

# 触摸屏确认（重点：DT 写 0x09，真机在 0x34）
sudo dmesg | grep -i -E "touch|1fd2|hid" > touchscreen.txt

# 音频拓扑
cat /proc/asound/cards > audio-cards.txt
aplay -l >> audio-cards.txt

# 电池/电源（供 power area 参考）
upower -d > upower.txt
cat /sys/class/power_supply/BAT*/uevent > battery.txt 2>/dev/null
```

把以上产物一起打包。

### P1 - 引导/固件信息

- **UEFI 版本**（BIOS setup 首页照片即可）
- 首次引导 UniXNU 时的照片 + `EFI/UniXNU/yoga-boot.log`（部署方式见上文 [阶段 A](#阶段-a--只验证引导的上游流程)）
- UEFI shell 里 `dh` 与 `memmap` 输出照片（如方便）

### 如何提交 / How to submit

1. **公开材料**（dmesg、EDID、DTS dump、日志、哈希、照片）：开 issue，用 **Device info** 模板
   （[.github/ISSUE_TEMPLATE/device-info.yml](.github/ISSUE_TEMPLATE/device-info.yml)），中文英文均可。
2. **固件二进制**（DriverStore 提取产物）：不在公开渠道传播。联系仓库 owner（issue 里说一句
   "我有固件"，我们会给你私密上传方式），仓库只登记哈希与用途。
3. **首次引导测试**：下载 Actions 的 `latitude-7455-usb-root-esp` 工件，按上文
   [阶段 A](#阶段-a--只验证引导的上游流程) 部署到外置 U 盘 FAT32 ESP，开机按 F12 选 USB 引导，拍照/录像回来。**全程不写内置盘。**

## Repository layout

| Path | Contents |
| --- | --- |
| [board.toml](board.toml) | Format 2 board definition（组件、内核参数、ADT、payload） |
| [dts/latitude_7455.dts](dts/latitude_7455.dts) | Stage 1 设备树（hamoa SoC 子集） |
| [configs/latitude_7455_macos_defconfig](configs/latitude_7455_macos_defconfig) | 内核 defconfig |
| [patches/](patches/) | XNU/ArmCpu 补丁序列（继承自 X1E 基线，SoC 级） |
| [tools/](tools/) | 打包、部署、日志解码（继承，板名已适配） |
| [porting.toml](porting.toml) | 13 项移植记录。CPU 和显示有实机验证，输入有主机验证，具体范围见各项证据和限制 |
| [.github/workflows/stage1-kernel.yml](.github/workflows/stage1-kernel.yml) | 主构建链 |

## Attribution & relationship

- **[ccmd16/UniXNU-yoga-slim7x](https://github.com/ccmd16/UniXNU-yoga-slim7x)** 提供 Stage 1 板卡结构、XNU 补丁序列、USB 根运行时和打包部署工具。
  Dell 分支在此基础上适配直连 USB-C、外置 Data 回放、GOP 显示、内置键鼠和温控。继承代码的署名见 [NOTICE.md](NOTICE.md)。
- **[mcclory/ubuntu-latitude-7455](https://github.com/mcclory/ubuntu-latitude-7455)** — 本机 Linux
  事实来源：触摸屏地址、固件提取坑、亮度 bug、设备矩阵。
- **[UniXNU](https://github.com/UniXNU/UniXNU)** 及其 sm8750 / sheng 组件上游。

## Safety & scope

- Stage 1 只从**外置 USB** 的 FAT32 ESP 引导，不触碰内置 NVMe、不修改 Windows 引导项。
- 仓库不包含任何 Apple、Qualcomm 或戴尔的专有二进制；macOS 镜像由 CI 按官方公开渠道拉取，
  固件由贡献者自备。
