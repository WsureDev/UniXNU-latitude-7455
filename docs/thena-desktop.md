# Latitude 7455 首次进入桌面后的驱动与性能记录

## 起点与证据范围

机主在 [e5ab065](https://github.com/WsureDev/UniXNU-latitude-7455/commit/e5ab06528823635d4adbc953d4ed1a55be2a0fcc) 确认 macOS 27.3 进入桌面，Wi-Fi 不可用。[进展 14](https://github.com/WsureDev/UniXNU-latitude-7455/discussions/1#discussioncomment-20979343) 记录了这次启动。后续改动均待真机复测。外置 USB-C 的两个日志槽 5499、5500 均通过 CRC 检查。5500 属于从 4297 开始的启动，末条时间约 8,173.691 秒，保留区有关闭请求，panic 标志为 0。日志只保留首尾各 1 MiB，中间缺 427,837 字节。下文使用保留的计数器和有边界的观测窗口。

* V2 以 persistent 模式 300 ms 打开，初始映射 90 / 1,989,669，最后可见 828,189。仍需在同一 V2 上确认重启后登录和文件保留。
* 温度峰值 72.1 °C，EC 发送计数 8,031、错误 0。传输成功无法证明风扇转速。本轮保持原有温控与 [DellSafety.h](../package/yoga-usb/DellSafety.h)。
* ELAN 精确模式下，0x54 报告 15,983 次，相对鼠标报告 0 次。活动上报接受 11,904 次，拒绝 0 次。双触点只有 2 帧，滚动输出 0。3,719 组活动到下一次画面变化的平均间隔 28.420 ms，484 组至少 33 ms，156 组至少 66 ms。动画也会结束计时，体感和双指滚动需单独验证。

## 先优化实测的大块写屏

最后可见的累计记录有 7,678 次 XR10 就绪，故障 0，写出 909,344,268 字节。共享映射命中 7,563 次，新增 115 次，驱逐 0。map 12.918 s，其中 flush 12.729 s。另有 copy 22.861 s、lock 11.853 s、GPU 34.588 s、wait 46.445 s，各组可能重叠。按已有日志分类，单次写入至少 1 MiB 的 187 次合计占 copy 14.369 s，约 62.9%，均值 76.8 ms。此分类只做统计。提交许可、等待、属性改写与 Setup 节拍计数均为零。

| Thena UI.elapsed_ms 换算的区间（秒） | 就绪次数 | 大块写入 | 观察 |
| --- | ---: | ---: | --- |
| 199.986–201.996 | 118 | 0 | 97 组输入到变化，均小于 66 ms |
| 6449.668–6457.706 | 49 | 40 | 大块拷贝 4,124.955 ms，全部拷贝 4,139.746 ms |

[写屏实现](../package/yoga-usb/DellFrame.h) 沿用 16 像素块、原有脏比较和电源失效规则。对齐且两个像素都需写时，共用一次整数转换和一次 64 位 volatile 写入，与上游 NativeLegacyRequest 的 GOP 存储宽度一致。单像素变化和非对齐行保留 32 位写入。禁止回读 GOP，保留 A8、行尾和干净邻居。无新增帧率、运行时间或重试限制。

MM1 在普通内存上用旧头文件和当前实现交替先后顺序，逐次核对像素、影子及写入量。2560 × 1596 XR10，各 100 对，Clang -O2。表内为每轮中位微秒，无法预测设备内存、缓存维护或实际桌面帧率。

| 区域 | e5ab065 | 本轮 |
| --- | ---: | ---: |
| 首帧 | 1566.875 | 797.041 |
| 全屏变化 | 2535.313 | 1841.520 |
| 连续半屏 | 1472.375 | 1129.084 |
| 单像素 | 391.417 | 395.979 |
| 无变化 | 387.958 | 394.459 |

```sh
work=$(mktemp -d)
git show e5ab065:package/yoga-usb/DellFrame.h > "$work/DesktopBaseline.h"
gop="$UNIXNU/drivers/GopFramebuffer"
clang++ -std=c++17 -O2 -Wall -Werror -mgeneral-regs-only -iquote "$work" -Ipackage/yoga-usb -I"$gop" tests/dell-copy-bench.cpp -o "$work/copy"
"$work/copy" 100
bash tests/dell-display.sh "$gop"
```

## 系统适配的交叉验证

* [同机 Ubuntu 26.10 用户记录](https://discourse.ubuntu.com/t/latitude-7455-on-26-10-built-it-twice-used-it-for-a-week-heres-whats-left/89825) 与 [社区构建记录](https://github.com/mcclory/ubuntu-latitude-7455) 提供 Linux 下固件、无线和 Freedreno/Turnip 经验。先核对机型和固件版本。另有 [Omarchy 同型号的硬件报告](https://arewearmyet.com/models/dell-latitude-7455/)和[板级作者整理的 Dell 固件版本](https://github.com/valpackett/firmware-dell-qcom/blob/trunk/README.md)。区分 7455 的 X1E 与 X1P，避免混用 5455 资源。其他系统的成功只说明硬件有可用路径。
* 本次采用 Linux 4282ca89 的 [机型 DTS](https://github.com/torvalds/linux/blob/4282ca8931bb8199f569bb2bb46752b22b6b31f4/arch/arm64/boot/dts/qcom/x1e80100-dell-latitude-7455.dts)、[Thena 公共板级文件](https://github.com/torvalds/linux/blob/4282ca8931bb8199f569bb2bb46752b22b6b31f4/arch/arm64/boot/dts/qcom/x1-dell-thena.dtsi)、[Hamoa SoC 定义](https://github.com/torvalds/linux/blob/4282ca8931bb8199f569bb2bb46752b22b6b31f4/arch/arm64/boot/dts/qcom/hamoa.dtsi)，与[早期主线补丁](https://lkml.iu.edu/hypermail/linux/kernel/2507.1/11816.html) 对读。以板级覆盖为准。CPU 是三簇，每簇四核，调频由 SCMI 协调。GPU 工作点涉及分档、ACD 和 RPMh。避免移用别的 SoC 的 EPSS 表或把 level 当 MHz。
* 5500 仅在启动早期留下 CPU 高频采样信息。沿用定时中断的读取节奏和采样线程，在日志记下每簇的 `Thena amu`。按总计数加权，active_MHz = cycles × 19.2 / ref，effective_MHz = cycles / core_us，duty_pct = 100 × ref / (19.2 × core_us)。core_us 是各核覆盖时间之和。ref 为零时无活跃频率结论。flat_us 表示两计数器均静止，无法区分休眠与冻结。gaps 标识倒退或不一致，deferred 会在下次汇入，overflow 表示计算失效。去除旧日志中的时长、占空比和频率筛选。未改电压和频率。

## Wi-Fi 板级证据与移植次序

| 来源 | 本机或源码证据 |
| --- | --- |
| 本机 Windows PnP、INF | FastConnect 7800，Dell NCM825A / WCN7850 hw2.0，17cb:1107，子系统 105b:e0ee，rev 01，段 4 的 01:00.0，Gen3 ×2。INF 选择 QcWlan_D_NCM825A，板文件 bdwlan_wcn785x_2p0_ncm825.elf |
| 本机静态 ACPI | PCI4.RP1.WLN 的 _DSM 函数 3 对应 BDFE 字符串 BDF_DE02。按 [ath12k ACPI](https://github.com/torvalds/linux/blob/4282ca8931bb8199f569bb2bb46752b22b6b31f4/drivers/net/wireless/ath/ath12k/acpi.c) 取 variant=DE02。未调用固件方法 |
| Thena 供电 | WCN_3P3 GPIO214 启动供电，WLAN_EN GPIO117，BT_EN GPIO116，共用 PMU。参考 [QCOM 上电序列](https://github.com/torvalds/linux/blob/4282ca8931bb8199f569bb2bb46752b22b6b31f4/drivers/power/sequencing/pwrseq-qcom-wcn.c) |
| PCIe4 | PERST# 146、CLKREQ# 147、WAKE# 148，双通道，PARF 0x01c08000、DBI 0x7c000000、配置窗口 0x7c100000。SPI 141–148、全局 156，ITS MSI 映射起点 0xc0000。内置 NVMe 走独立 PCIe6a |

1. 本轮 [DellWifi](../package/yoga-usb/DellWifi.cpp) 只在温控监视启动后读取 TLMM 和 GCC。按 [pinctrl](https://github.com/torvalds/linux/blob/4282ca8931bb8199f569bb2bb46752b22b6b31f4/drivers/pinctrl/qcom/pinctrl-x1e80100.c)、[GCC](https://github.com/torvalds/linux/blob/4282ca8931bb8199f569bb2bb46752b22b6b31f4/drivers/clk/qcom/gcc-x1e80100.c)、[GDSC](https://github.com/torvalds/linux/blob/4282ca8931bb8199f569bb2bb46752b22b6b31f4/drivers/clk/qcom/gdsc.c) 区分输出锁存、输入采样、复用状态、CFG_GDSCR 电源完成位、时钟状态和投票。使用只读映射与现有异常保护。未访问 PCI 配置、PHY 寄存器、BAR 或 DMA。失败页为未知。GPIO 输出锁存无法证明电压，时钟投票也无法证明链路已起。
2. 读取 `Thena WLAN pins` 与 `Thena WLAN pcie4` 两行。cbcr 和 votes 是有效位掩码，off 和 voted 必须与各自有效位配对。位序从低到高为 Slave、Master、Config、Aux、Pipe、SlaveQ2A、NorthSf、NorthAhb、PhyRate、PipeDiv2。先查共享电源和复位交接，再据实确定 PCIe4 控制器、PHY 与链路步骤。禁止从另一机型复制时序或盲读掉电总线。
3. 参考 [UniXNU 网络移植](https://unixnu.com/porting/network)、[Ath12kWifi](https://unixnu.com/drivers/ath12k-wifi) 和 [平台 ABI](https://github.com/UniXNU/Ath12kWifi/blob/f6bf561f92cc42761bdd417fce1d53fe1db9477c/include/nw_abi.h)，后续实现 Thena 的 lx_platform 与 nw_board，逐项验证 PCI 身份、MSI、SMMU/DMA，之后才进入 MHI、QRTR、QMI。现有 YogaEthernet 提供 WindowServer 所依赖的 en0/TimeSync，发送会丢包并返回 ENOBUFS。保留它直到真实接口可接管。
4. 在机主可用的[固件目录](https://gitlab.com/kernel-firmware/linux-firmware/-/tree/9a2a3333228a853a6e1f0fbb4ce0176335c337df/ath12k/WCN7850/hw2.0)核验了 AMSS、M3、board-2.bin 内的 PCI REGDB。board-2.bin SHA-256 为 `1480382c72a15c07bfd49881e50260150418f40459955662921e42198ec0d3ee`。相同 PCI 身份有无变体、DE01、DE02 三个候选，均列 chip 2、board 255。设备实际 QMI 仍未知。[QMI 驱动](https://github.com/torvalds/linux/blob/4282ca8931bb8199f569bb2bb46752b22b6b31f4/drivers/net/wireless/ath/ath12k/qmi.c) 在 board_info_valid 缺失时可回落至 0xff，故仅见 255 不够。必须同时采集 chip_info_valid 与 board_info_valid。未分发或加载任何无线固件。
5. 离线运行 `python3 tools/check-thena-wifi.py "$FW/ath12k/WCN7850/hw2.0" --variant DE02`。只给变体时预期 missing evidence，退出码 1。拿到有效响应后再传 `--qmi-chip-id` 与 `--qmi-board-id`。命中只验证目录元数据。最后仍须完成固件启动、WifiNet/Apple80211、签名用户态认证、扫描、关联、DHCP 和实际数据收发。

下一次对照请在同一外置盘上正常登录，分别观察静置、指针移动、双指滚动、拖动或放大窗口。比较同类操作的计数器增量、时长和温度，不预设结束时间。对外只分享脱敏数值，避免完整快照、账户资料和无线标识。
