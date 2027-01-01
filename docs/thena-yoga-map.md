# Latitude 7455 与 YOGA Air 14s 的 macOS 功能对照

2027-01-02 · Dell [9dbfefa](https://github.com/WsureDev/UniXNU-latitude-7455/commit/9dbfefa6a35da7814eec09627f6b853f2c3feae6) · USB-C 快照 5908 · Yoga [e1ce8a0](https://github.com/sqlsec/Snapdragon-Hackintosh/tree/e1ce8a02346cedc916cbd1c2065c2161aee63696)

**结论**　本机已经能打开桌面和部分应用。先打通一个能稳定收发数据的网络接口，再验证 Codex。并行准备原生触控板。继续沿用当前外置根盘、V2 登录卷和 Dell 温控。内置 NVMe 仅做资料核对。

## 核对范围

对照机是 [Yoga Slim 7x Gen 9 / 83ED，国内 YOGA Air 14s 骁龙版](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/docs/zh-CN/install.md#L35)。本表逐项拆分其 [README 功能表](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/README.md#L54)、[架构与组件](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/docs/zh-CN/architecture.md#L34)及本机特有设备。Yoga 侧水平均按项目公开说明和源码记录，未在另一台 Yoga 上独立复测。Dell 侧使用机主反馈、本机 Windows 的 PnP、驱动配置与静态 ACPI 表、内核日志、设备仓库和 [Linux Thena 板级定义](https://github.com/torvalds/linux/blob/4282ca8931bb8199f569bb2bb46752b22b6b31f4/arch/arm64/boot/dts/qcom/x1-dell-thena.dtsi)。Windows 存在的设备不能推导出 macOS 已可用。

| 观察 | 本机 7455 | 移植含义 |
| --- | --- | --- |
| 核心与版本 | X1E-80-100，12 核、32 GB 档，Adreno X1-85，macOS 27.3 构建配置 26C5035r | Yoga 主要实测为 78-100，其 legacy、26C60 配置和另一台 Dell 的 26C62 均需重新核对接口 |
| 启动与数据 | 快照 5907、5908 的 CRC 均通过。5908 约 1775 秒，panic 标志为零，V2 用 425 ms 恢复 829502 项，等于部署前计数 | 已有跨启动恢复证据，普通文件内容和具体应用仍需单独确认 |
| CPU 与温控 | SMP 三项掩码均 0xfff。末次有效活跃频率 2976 / 3418 / 3418 MHz。峰值 64.2 °C，EC 发送成功 1739 次、失败 0 次 | 先做负载对照，计数器无法证明调频策略或风扇转速 |
| 图形 | Metal 注册成功、GPU 自测成功。9509 次 XR10 就绪，零显示故障。每次 ≥1 MiB 写屏均值从 5500 的 76.837 ms 变为 5908 的 28.238 ms | 两次负载不同。等待峰值 580.879 ms，输入到画面变化均值 28.420 → 33.730 ms，不能推导整体提速 |
| 触摸板 | 精确模式 27437 帧、鼠标模式 0 帧、双指 2234 帧、滚动 238 次，活动接受 16888 次，拒绝 0 次 | [输入解析](../package/yoga-usb/DellInput.h)收到触点，[HID 服务](../package/yoga-usb/DellHid.cpp)只发布鼠标。滚动计数不能证明手势或轻点可用 |
| 无线 | 控制器和 PHY 域均 up，rail、wlan、perst_n 均 out1。cbcr=3ff、off=40、votes=3ff、voted=33f，均为十六进制 | [观察器](../package/yoga-usb/DellWifi.h)读到 NorthSf 的关闭标志。它与 NorthAhb 都无投票位，不能据此推断故障或擅自开时钟 |
| 本机变体 | 内屏 AUO0BA4，物理 2560×1600，GOP 2560×1596。触屏 LXST2021，ACPI TSC1 的初始化方法将 TPLB 写入资源缓冲区。前摄配置 OV02E10 | 不沿用其他机器的 LGD 面板、触屏地址、Yoga OLED 时序和 OV02C10 寄存器表。辅助摄像头配置也需独立验证 |

## 优先顺序和依赖

1. **无线主线**　Windows 只读查询确认上游 0004:00:00.0 为 17cb:0111，端点 0004:01:00.0 为 17cb:1107 / 105b:e0ee，Gen3 ×2。现有 [DellWifi.cpp](../package/yoga-usb/DellWifi.cpp) 仅读 TLMM 和 GCC。先按 Yoga 探针的分阶段思路，重新确认供电和时钟访问条件，再读链路、配置窗口、端点身份、D0、根端与端点 COMMAND、AER。不可对掉电总线盲读。该阶段不重训链路，不改电源、BAR 或 DMA，也不访问 NVMe 的 PCIe6a。
2. **把根端与网卡分开验证**　[同机型成功报告](https://github.com/sqlsec/Snapdragon-Hackintosh/issues/107#issuecomment-8243462717)显示，另一台 7455 的 BHI 失败伴随上游 Unsupported Request，仅在根端口允许总线主控后固件才启动。[独立分支 de5890e](https://github.com/qw-dmz/Snapdragon-Hackintosh/commit/de5890eff4faf80edfcde1c639eb7febbd2301cd) 有可选改动及模拟测试。MM1 以 ASan 和 UBSan 通过该内存用例。本机未确认存在这个故障。实际变更前核实设备归属、DMA 可见范围和中断，保留其他位，记录读回和错误，不套用整字常量。Yoga 主线不包含该分支开关。
3. **接入协议和用户态**　按 [独立 Ath12k 构建](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/tools/stage5-wifi/prepare-ath12k.sh) 参考版本 61c3fac 和相配接口评估移植。先验证 MHI/BHI、QMI 响应与校准，再接收发队列、Apple80211、签名的 supplicant 与 launchd。DE02 只是静态线索，QMI 必须保留两个有效位。[固件核验说明](thena-desktop.md)记录了 0xff 回退。另一台 7455 还遇到缺少 org.x1e.wifi.supplicant 导致无扫描。现有 [en0](../package/yoga-usb/YogaEthernet.cpp) 供 TimeSync 使用，需保留启动依赖。
4. **独立有线备选**　若有可直连网卡，先查实际 USB 描述符。仅在确认与 0x0A800000 外置根盘控制器隔离后，评估 USB-A 一侧 0x0A400000 的主机接入。Yoga 的通用 xHCI、内核保留清单和 ASIX 实测值得复用。当前 USB 存储专用路径没有通用外设枚举，插入网卡或手机无法直接保证联网。
5. **验收网络与 Codex**　网络菜单和扫描之后，分别记录关联、双向数据、DHCP、路由、DNS、校时和 TLS，测试重连与持续请求。再在正常 macOS 环境登录 Codex，完成一个无敏感数据的本地任务。两条网络路线共用这套验收。
6. **输入与其他子系统**　复用 Dell 的 I²C、ELAN 量程与接触 ID，对照 [Yoga 多触点服务](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/tools/stage1-kc/native-input/hid-mt2.h) 和 [KC 保留清单](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/tools/stage1-kc/kc-keep-x1e.txt#L17)。确认系统接管前保留鼠标回退，接管后防止同一动作重复投递。随后按依赖推进通用 USB、电池与背光、同负载性能、音频与传感器、视频、相机、NPU、外屏、USB4、睡眠。每次只改变一个模块，按下表单独验收。确有风险边界时统一写进 DellSafety.h，注明证据、单位与行为。

## 下次 macOS 内采样

已有材料足以开始 PCIe4 与输入工作，无需为采样专门重启。下次进入系统后，如已能将 [只读脚本](../tools/sample-thena-macos.sh) 放进 macOS，可在终端运行 `/bin/sh sample-thena-macos.sh`。它打印系统构建、CPU 与内存、IORegistry 类数量、无线端口和路由状态。无需 sudo，不发包，不写文件，避免导出完整设备树、网络名和凭据。MM1 仅验证脚本可运行。类不存在也可能是驱动使用了其他名称。没有传文件通道时，先用现有 USB 日志。如果方便，在终端查看 `ifconfig -l` 以及系统设置是否有单独的触控板面板即可。PCI 配置、AER 和固件阶段要由下一版内核采集。

## 如何读表

“已验证”只针对该行列出的能力。“部分可用”表示部分路径有直接证据。“待接入”表示当前版本仍缺功能模块。“待实测”表示需要应用、外设或人工观察。“硬件不同”表示需另做板级匹配。“上游待验证”表示 Yoga 项目也未给出该项的完整验收。分项难度和范围不同，不能按行数计算完成率。

共 20 个模块、112 项。已验证 14，部分可用 14，待接入 60，待实测 5，硬件不同 9，上游待验证 10。

## 1. 网络与开发

| 项目 / Dell 状态 | Yoga 实现与源码 | 7455 差异和依据 | 下一步和验收 |
| --- | --- | --- | --- |
| **PCIe4 供电状态采集**<br>已验证 | 按时钟和电源可读性分阶段检查<br>[X1EWifiProbe.cpp](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/tools/stage1-kc/native-wifi/X1EWifiProbe.cpp#L15) | 供电和复位输出锁存均高，控制器与 PHY 域均 up。NorthSf 关闭<br>依据 · 快照5908 cbcr=3ff off=40 votes=3ff voted=33f | 本项仅代表采集有效。核对访问条件，不强开时钟<br>验收 · 同一冷启动下核对 PARF 可访问性及 LTSSM |
| **WCN7850 枚举**<br>待接入 | 先检查链路及 PCI 端点<br>[X1EWifi.cpp](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/tools/stage1-kc/native-wifi/X1EWifi.cpp#L661) | Windows 段 4 为 17cb:0111 → 17cb:1107，Gen3 ×2，子系统 105b:e0ee<br>依据 · Win PnP 直接父设备和链路属性，DellWifi.cpp 尚未读 PCI | 记录链路、配置窗、根端与端点命令及 AER<br>验收 · 确认 0004:01:00.0 身份、D0 和能力，隔离 NVMe |
| **根端口总线主控**<br>待接入 | Yoga 原实现只在端点设置 COMMAND<br>[X1EWifi.cpp](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/tools/stage1-kc/native-wifi/X1EWifi.cpp#L712) | 同型号 26C62 报告需上游端口 BME。本机未知<br>依据 · 社区 #107，MM1 已过对方模拟用例，无真机写入 | 先对照根端与端点。确认 DMA 归属和设备身份后，再按条件验证板级修正<br>验收 · 对比 BHI 前后 COMMAND、AER、固件阶段和错误 |
| **PCI 资源与中断**<br>待接入 | 板端负责 BAR、出站映射、DMA 和 DWC iMSI<br>[X1EWifi.cpp](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/tools/stage1-kc/native-wifi/X1EWifi.cpp#L95) | Hamoa PCIe4 为 DMA coherent，DTS 有 MSI 映射。当前交接状态未知<br>依据 · hamoa.dtsi 与 5908 仅可确认板级前提 | 分别验证地址可见性、缓存与中断路由，不预设直通<br>验收 · 固件启动前确认映射、事件计数与回收路径 |
| **无线固件与校准**<br>部分可用 | Ath12k 独立组件加 WCN7850 固件包<br>[make-wifi-addon.py](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/tools/stage5-wifi/make-wifi-addon.py#L25) | NCM825A，ACPI 变体 DE02，目录三个候选。设备 QMI 未取<br>依据 · Windows INF、静态 ACPI、check-thena-wifi.py | 分开核验 MHI、BHI、QMI 有效位与板级数据，不分发固件<br>验收 · 核对固件版本、chip 与 board 有效位、校准和监管域 |
| **Ath12k 与网络数据面**<br>待接入 | 独立构建 Ath12k，向现有 en0 挂接收发<br>[X1EEthernet.cpp](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/tools/stage1-kc/native-display/X1EEthernet.cpp#L11) | YogaEthernet 仅提供 TimeSync，占位发送返回 ENOBUFS<br>依据 · 快照5908 en0 registered，YogaEthernet.cpp | 保留桌面依赖，移植接口与收发队列，断网时安全卸载<br>验收 · 双向计数、DHCP、断连重连后桌面存活 |
| **网络菜单与扫描**<br>待接入 | Apple80211 连接系统选网界面<br>[X1EApple80211.cpp](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/tools/stage1-kc/native-wifi/X1EApple80211.cpp#L3) | 机主确认 Wi-Fi 不可用，本内核仅有只读板级采集<br>依据 · DellWifi.cpp、机主，快照5908 | 检查 airportd 接口、驱动匹配及扫描控制端<br>验收 · 菜单可开关并持续列出附近网络，日志只记数量 |
| **认证与开机重连**<br>待接入 | WPA2、WPA3，打包 supplicant 与 launchd 配置<br>[build-kc-x1e.sh](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/tools/stage1-kc/build-kc-x1e.sh#L1154) | 本机未集成用户态组件。另一台 7455 缺服务时零扫描<br>依据 · #107 同型号记录，当前构建脚本无此安装项 | 按本机系统版本签名与安装，确认服务确实持有控制端<br>验收 · 分别验证关联、获取地址、重启后自动加入 |
| **Codex 工作流**<br>待接入 | 参考其联网能力，未找到该设备 Codex 端到端证明<br>[install.md](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/docs/zh-CN/install.md#L425) | 能运行部分应用，尚无可用外网<br>依据 · 机主报告和本机 en0 占位实现 | 先核验 DNS、时钟、HTTPS 和持续传输，再验证客户端<br>验收 · 正常登录后在空测试目录完成一次无敏感数据的任务 |

## 2. USB 网络

| 项目 / Dell 状态 | Yoga 实现与源码 | 7455 差异和依据 | 下一步和验收 |
| --- | --- | --- | --- |
| **ASIX 千兆网卡**<br>待接入 | AX88179A 局域网单流接收实测 945.81 Mbps<br>[usb3-throughput.md](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/docs/zh-CN/usb3-throughput.md#L9) | 仅有历史设备记录，芯片后缀和接口模式未确认<br>依据 · Win PnP 历史 0B95:1790，当前离线 | 读取接口描述符并匹配系统网卡驱动<br>验收 · 验证取址、网关和双向局域网吞吐 |
| **Realtek 千兆网卡**<br>待接入 | 通用 USB 主机可供网卡挂接，未见此型号实测<br>[X1EUsbXhci.cpp](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/tools/stage1-kc/native-usb/X1EUsbXhci.cpp#L1237) | 现有 en0 会丢弃发送包，不能承载网卡数据<br>依据 · Win PnP 历史 0BDA:8153，YogaEthernet.cpp | 按实际描述符区分 CDC 和厂商接口<br>验收 · 检查驱动绑定、实际收发和拔插恢复 |
| **手机 USB 共享**<br>上游待验证 | 通用主机具备枚举基础，未见共享网络实测<br>[architecture.md](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/docs/zh-CN/architecture.md#L44) | 现有 CDC ACM 是串口，手机记录只证明曾连接<br>依据 · YogaUsbConsole.cpp，Win PnP 历史 22B8:2E76 | 核对开启共享时的网络接口类与数据端点<br>验收 · 按实际协议检查取址、DNS 和公网访问 |

## 3. 无线协同

| 项目 / Dell 状态 | Yoga 实现与源码 | 7455 差异和依据 | 下一步和验收 |
| --- | --- | --- | --- |
| **蓝牙控制器**<br>待接入 | GENI UART、QCA 固件、H4 与系统蓝牙服务<br>[X1EBluetooth.cpp](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/tools/stage1-kc/native-bt/X1EBluetooth.cpp) | WCN 共用 PMU，Thena UART14，需核实引脚与本机 NVM<br>依据 · Win PnP QCOM0C6B，快照5908 bt=in0 | 核对 UART、中断、供电归属和 Dell 固件，避免复位运行中的 Wi-Fi<br>验收 · 读取 HCI 版本，连接鼠标，断开再配对 |
| **蓝牙音频和共存**<br>待接入 | 配套 BlueTool 与蓝牙服务<br>[x1e-bluetool.c](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/tools/stage5-bt/x1e-bluetool.c) | 蓝牙未启动，音频通路待验证<br>依据 · 当前构建无对应 H4 组件 | 在基本配对通过后验证音频和共存<br>验收 · 并行播放和网络传输，核对断音和断流 |
| **AirDrop**<br>待接入 | AWDL 数据通道和系统协同<br>[X1EWifiAwdl.cpp](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/tools/stage1-kc/native-wifi/X1EWifiAwdl.cpp) | Wi-Fi、蓝牙均未完成<br>依据 · 当前构建无 AWDL 桥接 | 基础联网稳定后再接 AWDL<br>验收 · 与 Mac 双向发送测试文件并核验内容 |
| **接力、副屏与 iPhone 镜像**<br>上游待验证 | 上游未验证<br>[README.md](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/README.md#L74) | 尚缺无线协同等依赖<br>依据 · Yoga 实测表未确认，Dell 未测 | 将三项分开验证，不从 AirDrop 外推<br>验收 · 分别验证接力、Sidecar 及镜像 |

## 4. 输入

| 项目 / Dell 状态 | Yoga 实现与源码 | 7455 差异和依据 | 下一步和验收 |
| --- | --- | --- | --- |
| **内置键盘基础输入**<br>已验证 | ITE 键盘通过报告 0x32 上报按键<br>[hid-keyboard.h](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/tools/stage1-kc/native-input/hid-keyboard.h#L26) | QTEC0001 走 I²C0，报告 ID 为 1<br>依据 · Win PnP QTEC0001，快照5908 接受 41 个有效报告 | 保留 Dell 键盘路径，补齐组合键回归<br>验收 · 登录后验证修饰键、连按、松键与中文输入 |
| **功能键与媒体键**<br>待接入 | 转发 Consumer 用法，处理亮度键<br>[keyboard.cpp](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/tools/stage1-kc/native-input/SnapI2CHID/keyboard.cpp#L67) | 识别后忽略报告 2，未转发媒体键<br>依据 · DellInput.h 第 175 行，Win PnP 有用户控制设备 | 核对 QTEC 描述符，按实际用法映射<br>验收 · 逐键检查音量、静音、亮度与 Fn 锁定，避免重复触发 |
| **键盘锁定指示灯**<br>待接入 | 把系统 LED 状态写回键盘<br>[keyboard.cpp](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/tools/stage1-kc/native-input/SnapI2CHID/keyboard.cpp#L188) | 当前键盘只发输入，未实现输出报告<br>依据 · DellHid.cpp 的 setReport 返回不支持 | 先核实键盘是否声明 LED 输出及实际位域<br>验收 · 切换大小写锁定，对照灯态与系统状态 |
| **触控板精确模式**<br>已验证 | 解析 PTP 描述符，切换模式并检查读回<br>[ptp.cpp](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/tools/stage1-kc/native-input/SnapI2CHID/ptp.cpp#L33) | ELAN 通过 Feature 3 切至 PTP，报告 0x54<br>依据 · 快照5908 精确帧 27437，鼠标模式帧 0 | 沿用 Dell 总线和模式切换，核实五槽位域<br>验收 · 冷启动与控制器复位后核对模式和帧计数 |
| **单指移动与物理按压**<br>部分可用 | 支持相对指针和原生触控板交接<br>[pointer.cpp](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/tools/stage1-kc/native-input/SnapI2CHID/pointer.cpp#L157) | 单指转相对位移，物理按压只转主键<br>依据 · 机主看到鼠标，DellInput.h 读取按钮位 | 保留可用鼠标路径，独立跟踪物理按键释放<br>验收 · 慢移、快移、按住拖动后松手，检查有无跳点或黏键 |
| **双指横纵滚动**<br>部分可用 | 支持滚动阶段与惯性，原生接管后停止重复派发<br>[engine.c](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/tools/stage1-kc/native-input/hid-ptp/engine.c#L95) | 双指质心位移转 Wheel 与 AC Pan，未上报滚动阶段<br>依据 · 快照5908 双指帧 2234，滚动帧 238 | 优先交给系统处理，保留原有滚轮回退<br>验收 · 横纵慢滚、快速甩动和反向，检查惯性与重复滚动 |
| **轻点与辅助点按**<br>待接入 | 原生模式由系统识别，回退支持单指和双指轻点<br>[engine.c](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/tools/stage1-kc/native-input/hid-ptp/engine.c#L268) | 只读物理按钮，无轻点按下和释放事件<br>依据 · DellInput.h 仅转发物理点击位 | 优先沿用系统轻点偏好，不照搬上游时间或位移阈值<br>验收 · 开关轻点，验证单指、双指、拖动和打字防误触 |
| **双指物理按压**<br>待接入 | 单键触控板可把双指按压映射为辅助键<br>[X1EClickpad.h](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/tools/stage1-kc/native-input/X1EClickpad.h#L10) | PTP 路径只传一个按钮位<br>依据 · DellInput.h 第 214 行 | 核实系统辅助点按偏好，避免与原生栈重复派发<br>验收 · 双指按下后先抬一指，确认只点一次并完整松键 |
| **原生多指手势**<br>待接入 | 以报告 2 封装 0x31 多触点帧，响应设备属性查询<br>[hid-mt2.h](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/tools/stage1-kc/native-input/hid-mt2.h#L3) | 仅发布鼠标，三指以上不输出触点，未答复 Feature 查询<br>依据 · DellInput.h、DellHid.cpp，机主确认显示为鼠标 | 核对目标驱动匹配条件，保留触点 ID、时序、抬指与实际尺寸<br>验收 · 核对系统触控板面板，实测捏合、三指调度中心与四指切换 |
| **触控板接管与回退**<br>待接入 | 检测原生帧消费者，接入或退出时交接指针<br>[ptp.cpp](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/tools/stage1-kc/native-input/SnapI2CHID/ptp.cpp#L147) | 只有鼠标服务，尚无多触点消费者检测<br>依据 · DellHid.cpp，README.md 标明系统为 26C5035r | 在目标系统核实驱动与消费者挂载关系，仅记录状态和计数<br>验收 · 对照登录前后与注销重登，确保指针不断且事件不重复 |
| **内置触摸屏控制器**<br>硬件不同 | Goodix 27C6 系列使用 I²C9 地址 0x14<br>[build_x1e_adt.py](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/tools/stage1-kernel/build_x1e_adt.py#L410) | LXST2021。DTS 记 0x09，另一台报告 0x34。本机地址由固件动态填入<br>依据 · Win PnP TSC1，DSDT 的 _INI 将 TPLB 写入 I²C 描述符 | 取得运行态总线资源，再按本机 HID 描述符处理<br>验收 · 按本机资源核对控制器与触点布局，避免盲扫写入 |
| **内置触屏与显示绑定**<br>待接入 | 发布 Digitizer，按 displayUUID 绑定内屏<br>[publish.cpp](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/tools/stage1-kc/native-input/SnapI2CHID/publish.cpp#L136) | 驱动仅处理键盘和触控板，尚无触屏服务<br>依据 · DellInput.h 仅列 Keys 与 Pad | 依据本机 HID 描述符发布触屏并关联实际内屏<br>验收 · 点选四角、拖动和多指，接外屏后复核触摸落点 |

## 5. 显示

| 项目 / Dell 状态 | Yoga 实现与源码 | 7455 差异和依据 | 下一步和验收 |
| --- | --- | --- | --- |
| **内屏基础显示**<br>已验证 | 2944×1840 三星 OLED 内屏<br>[README.zh-CN.md](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/README.zh-CN.md#L58) | AUO0BA4 物理 2560×1600，固件交接 2560×1596<br>依据 · Win PnP AUO0BA4，快照5908 GOP 2560×1596 | 沿用实测可见行数与步长，核对底部边界<br>验收 · 冷启动核对桌面、四角、最底行和黑屏恢复 |
| **内屏刷新率**<br>硬件不同 | 面板支持 60 与 90 Hz 切换<br>[X1EDpuTiming.h](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/tools/stage1-kc/native-display/X1EDpuTiming.h#L95) | Windows 当前 60 Hz，模式表另列约 48 Hz<br>依据 · Win PnP 与 WMI 模式表，YogaDisplay.cpp 仅记录回调频率 | 核实本机 EDID 和实际垂直同步，排除 Yoga 专属时序<br>验收 · 对照面板声明、系统模式和实测垂直同步间隔 |
| **内屏 HiDPI 缩放**<br>待实测 | 实测 9 档 HiDPI<br>[README.zh-CN.md](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/README.zh-CN.md#L58) | 已有 216 dpi 标记，可选缩放档位尚未实测<br>依据 · 快照5908 的 dpi=216、set=1，YogaDisplay.cpp | 在 macOS 核对逻辑尺寸、实际像素和可选模式<br>验收 · 切换可用档位，检查清晰度、裁切及重登后保留 |
| **XR10 桌面输出**<br>已验证 | 显示管线支持 XR10 帧与 10 位扫描输出<br>[X1EDpu10Bit.h](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/tools/stage1-kc/native-display/X1EDpu10Bit.h#L3) | XR10 源转为每通道 8 位后写入 GOP<br>依据 · 快照5908 XR10 9509 帧、故障 0，DellFrame.h | 保留当前转换路径，另行核实面板位深<br>验收 · 用灰阶与纯色图验证通道顺序、色阶和边界 |
| **手动亮度**<br>待接入 | 系统亮度请求通过 eDP AUX 控制 OLED 背光<br>[X1EBacklight.h](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/tools/stage1-kc/native-display/X1EBacklight.h#L3) | 未接入亮度服务，AUO 控制方式待确认<br>依据 · Win PnP AUO0BA4，porting.toml 记录背光限制 | 先核对 AUO 背光能力和控制方式，再接系统亮度<br>验收 · 对照滑块、亮度键与实际亮度，核对恢复原值 |
| **自动亮度**<br>待接入 | 经 ADSP 读取环境光，向 CoreBrightness 发布传感器<br>[install.md](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/docs/zh-CN/install.md#L427) | 有感知设备，尚未确认能提供环境照度<br>依据 · Win PnP 可见 Qualcomm 感知设备，未见独立环境光设备 | 确认传感器类型及照度通道，再关联亮度服务<br>验收 · 遮挡与补光时核对照度变化和自动亮度开关 |
| **原彩与夜览**<br>待接入 | DPU 色彩矩阵承接原彩和夜览调节<br>[X1EDpuPcc.h](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/tools/stage1-kc/native-display/X1EDpuPcc.h#L3) | 现有 GOP 像素转换未提供动态色彩矩阵<br>依据 · DellFrame.h、YogaXr10.h | 核实面板色域、色温数据和系统色彩控制接口<br>验收 · 分别切换夜览与原彩，核对白点和关闭后恢复 |
| **可选灵动岛**<br>上游待验证 | 26C60 可按活动显示，重现脚本仍待上游复测<br>[install.md](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/docs/zh-CN/install.md#L252) | 本机构建 26C5035r，未验证组件兼容性<br>依据 · README.md 标明 26C5035r | 保持原组件，先核对系统构建和资源差异<br>验收 · 仅在可回退副本核对活动卡片出现与消失 |
| **可选紧凑菜单栏**<br>待接入 | 26C60 实测菜单栏从 45 pt 缩至 35 pt<br>[install.md](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/docs/zh-CN/install.md#L313) | 系统构建与屏幕缩放均不同，未启用<br>依据 · README.md、快照5908 的 216 dpi | 先核对资源版本和当前逻辑高度，保留原界面<br>验收 · 检查菜单命中、全屏应用、活动卡片和回退 |
| **USB-C 外屏 DP 链路**<br>硬件不同 | 通过 Type-C 协商、重定时器与 DP 控制器输出<br>[X1ETypecDp.h](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/tools/stage1-kc/native-display/X1ETypecDp.h#L3) | 板级资料列两个 Type-C 口，PS8833 总线路由不同<br>依据 · x1-dell-thena.dtsi 的 I²C3 和 I²C7 | 先核实两口路由、方向、热插拔与显示器能力<br>验收 · 避开启动盘口，逐口正反接核对热插拔和 EDID |
| **外屏镜像、扩展与缩放**<br>待接入 | 三口实测 3840×2400 60 Hz，2560×1600 屏有 10 档 HiDPI<br>[README.zh-CN.md](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/README.zh-CN.md#L70) | 只交接内屏 GOP，尚无外屏帧缓冲或模式表<br>依据 · YogaDisplay.cpp 仅注册内屏 | 按接收端 EDID 创建外屏服务和模式列表<br>验收 · 测试扩展、镜像、主屏切换、缩放及拔插后恢复 |
| **外屏高刷新率**<br>待接入 | 3840×2400 120 Hz 仅左上口实测，采用 6 位加抖动<br>[benchmarks.md](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/docs/zh-CN/benchmarks.md#L44) | 尚无本机外屏链路带宽与显示时序证据<br>依据 · YogaDisplay.cpp、x1-dell-thena.dtsi | 依实际带宽、色深和显示器声明选档，避免套用上游时序<br>验收 · 在支持的模式核对同步频率、欠载、色阶和内屏稳定性 |
| **单线外接触控屏**<br>待接入 | CYS 2560×1600 一线传画面、触控与 USB，支持十指<br>[README.zh-CN.md](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/README.zh-CN.md#L71) | 缺外屏及对应 USB 触控设备的显示绑定<br>依据 · YogaDisplay.cpp、DellHid.cpp 均无外屏触控关联 | 核实外屏及其 HID 描述符，按实际显示标识绑定<br>验收 · 单线连接后测试触点、四角和 USB，核对拔插后不串屏 |

## 6. 图形与性能

| 项目 / Dell 状态 | Yoga 实现与源码 | 7455 差异和依据 | 下一步和验收 |
| --- | --- | --- | --- |
| **Adreno 启动与围栏**<br>已验证 | GMU、电源、命令环、GPU 页表<br>[X1EAdrenoGmu.cpp](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/tools/stage1-kc/native-gpu/X1EAdrenoGmu.cpp) | 同为 X1-85，保留本机固件与映射<br>依据 · 快照5908 GPU selftest 状态 0、围栏 8/8 | 复用命令依赖和页表回归测试<br>验收 · 连续渲染，检查超时、重置和错误 |
| **Metal 桌面合成**<br>部分可用 | 内核加速器配套用户态 Metal 插件<br>[build-bundle-on-mac.sh](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/tools/stage4-native-metal/build-bundle-on-mac.sh) | 驱动注册、呈现和桌面已证实，具体应用 GPU 路径待核实<br>依据 · 快照5908 Metal 阶段 5、注册 1，GPU 附件 5 个匹配 | 保留当前配对版本，先核验应用设备选择及队列<br>验收 · Metal 小程序校验渲染结果，再看真实应用 |
| **OpenCL 计算**<br>待实测 | 项目公布独立 GPU 计算测试<br>[README.md](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/README.md#L48) | 本机尚无 OpenCL 输出正确性证据<br>依据 · 快照5908 只有 GPU 自检和注册 | 查设备并运行小型计算用例<br>验收 · 与 CPU 参考结果逐项比对 |
| **压缩扫描输出与节能**<br>待接入 | UBWC 表面、围栏与 GPU 动态功耗<br>[X1EScanoutUbwc.h](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/tools/stage1-kc/native-gpu/X1EScanoutUbwc.h) | 当前桌面依赖 XR10 转换与 GOP 拷贝<br>依据 · DellFrame.h、快照5908 总写入约 1694 MiB | 先确认显示、Metal、合成器三方格式与行距<br>验收 · 对比灰阶、花屏、唤醒与拷贝字节数 |
| **呈现与拖窗延迟**<br>部分可用 | 原生窗口拖动及帧时序工具<br>[native_window_drag.m](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/tools/frame-pacing/native_window_drag.m) | 本轮大块拷贝均值下降，等待峰值仍约 581 ms<br>依据 · 快照5500 与 5908 的负载和时长不同 | 统一窗口、分辨率和操作，拆开 GPU 等待与写屏<br>验收 · 重复相同拖动，比较延迟分布和帧间隔 |
| **照片与色彩兼容**<br>待实测 | 可选 Photos XR 和 Color LCD 修正<br>[README.en.md](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/tools/stage4-native-metal/photos/README.en.md) | 机主未确认照片缩略图或色彩异常<br>依据 · 当前驱动没有这一选件的验证记录 | 先在同一素材集复现，再按版本选取修正<br>验收 · 检查缩略图、缩放、渐变与颜色 |
| **着色器缓存**<br>部分可用 | 共享 PCM 与 AIR 缓存，降低首次编译开销<br>[prewarm-ro-pcm-cache.sh](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/tools/stage4-native-metal/prewarm-ro-pcm-cache.sh) | 本机已有缓存路径，命中率未知<br>依据 · 快照5908 已映射 NativeAdrenoMetal.cache | 记录冷启动和重复启动，按插件版本区分<br>验收 · 浏览器与应用分别比较首次及重复渲染 |

## 7. CPU 与内存

| 项目 / Dell 状态 | Yoga 实现与源码 | 7455 差异和依据 | 下一步和验收 |
| --- | --- | --- | --- |
| **三簇与多核调度**<br>已验证 | 三簇拓扑与启动补丁<br>[X1ECpuTopology.h](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/tools/stage1-kc/native-display/X1ECpuTopology.h) | X1E-80-100 与 78-100 同为十二核，频率档位不同<br>依据 · Win CPU 12 核，快照5908 up/timer/ipi 均为 0xfff，sched=1 | 沿用本机拓扑，按簇归集计数<br>验收 · 三簇并发工作并检查每核定时器和中断覆盖 |
| **性能与活动采样**<br>已验证 | CPU 频率和性能测试套件<br>[cpu_freq_probe.c](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/tools/frame-pacing/cpu_freq_probe.c) | 按 AMU 活跃计数与时间加权，保留覆盖率<br>依据 · 快照5908 末次有效活跃频率 2976、3418、3418 MHz | 与温度、合成和 IO 同期记录<br>验收 · 对比空闲和同一操作下的有效频率 |
| **动态调频**<br>待接入 | CPUCP 邮箱与 SCMI 性能域<br>[X1ECpuFreq.h](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/tools/stage1-kc/native-display/X1ECpuFreq.h) | 本机只确认能读计数器，无闭环调频证据<br>依据 · YogaTelemetry.h，快照5908 早期 level=0 但 AMU 有效 | 先查询每域可用档与固件归属，保留热保护<br>验收 · 按簇核对请求、实际频率、温度和空闲恢复 |
| **内存带宽调节**<br>待接入 | MEMLAT 与 CPUCP 共用 SCMI 通道<br>[X1EMemlat.h](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/tools/stage1-kc/native-display/X1EMemlat.h) | 无法从 CPU MHz 推断 DRAM 带宽<br>依据 · 本机 YogaUsbTransport.cpp 仅见采样，未验 MEMLAT | 测实际带宽，确认协议支持与资源所有者<br>验收 · 固定负载对比吞吐、功耗及 UI 时延 |

## 8. 平台与启动

| 项目 / Dell 状态 | Yoga 实现与源码 | 7455 差异和依据 | 下一步和验收 |
| --- | --- | --- | --- |
| **启动到桌面**<br>已验证 | 原厂 UEFI、DarwinBoot、XNU EL1 并加载 KC<br>[architecture.md](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/docs/zh-CN/architecture.md#L5) | 保留 26C5035r 和外置 USB-C 根盘，独立 V2<br>依据 · 机主已两次确认进入桌面，本次可启动部分软件 | 按模块增加驱动，保留可启动的旧内核<br>验收 · 冷启动进入 Finder 并打开同一应用 |
| **系统版本与驱动接口**<br>部分可用 | legacy 用 26B123 驱动，另有 26C60 及对照配置<br>[verify_26c60.py](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/tools/stage1-kc/verify_26c60.py) | 本机构建配置为 26C5035r，核对内核和用户态两侧接口<br>依据 · board.toml、构建清单，快照5908 实际可启动 | 逐个核对外部符号、类布局、内核页大小与签名<br>验收 · 每次仅加入一个驱动，核对加载与原功能回归 |
| **设备树与固件**<br>部分可用 | 由机型配置生成 Apple 设备树，传入固件附件<br>[build_x1e_adt.py](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/tools/stage1-kernel/build_x1e_adt.py) | CPU、总线可以参考。同机 ACPI 及 Thena DTS 优先于 83ED<br>依据 · Win PnP X1E80100、Dell ACPI，快照5908 ADT 匹配 GPU | 把设备地址、中断、电源和固件来源按子系统核实<br>验收 · 逐项比对系统树、真实设备 ID 和驱动匹配 |
| **内存可用范围**<br>部分可用 | UEFI 内存窗口与窗口外可用页接管<br>[architecture.md](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/docs/zh-CN/architecture.md#L17) | 32 GB 档。已接管部分窗口外页，实际可用总量待查<br>依据 · 快照5908 窗口外新增 333488 页，拒绝 0 页 | 分别取 hw.memsize、hw.pagesize 和可用内存数据<br>验收 · 比对系统报告和内存压力下稳定性 |
| **APFS V2 映射恢复**<br>已验证 | 内置 NVMe 与 APFS 数据路径<br>[X1ENVMeBlock.cpp](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/tools/stage1-kc/native-nvme/X1ENVMeBlock.cpp) | 外置 V2 覆盖层重复打开成功<br>依据 · 快照5908 resumed，829502 个映射槽，425 ms，persistent | 保持现有几何与外置布局<br>验收 · 重启前后验证一份普通测试文件，另验密码登录 |
| **登录与用户软件**<br>部分可用 | 配套桌面组件和登录后辅助服务<br>[desktop_payload.py](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/tools/stage1-kc/desktop_payload.py) | 本机已有本地账户，应用清单和兼容性未知<br>依据 · 机主确认运行部分软件，快照5908 有 WindowServer | 按应用记录启动、渲染、存取和退出结果<br>验收 · Finder、终端、浏览器、开发工具各做一次完整操作 |
| **软件加密服务**<br>部分可用 | X1ESoftwareAES 对接 IOAESAccelerator<br>[X1ESoftwareAES.cpp](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/tools/stage1-kc/native-aes/X1ESoftwareAES.cpp) | 沿用本平台现有实现，只确认服务注册<br>依据 · 快照5908 IOAESAccelerator registered | 保持现有服务，区分本地登录与硬件安全能力<br>验收 · 分别核对磁盘挂载和钥匙串使用，不推定 FileVault |
| **诊断和回退**<br>已验证 | 启动备份、事务式更新与日志读取<br>[update.py](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/tools/update.py) | 外置 EFI 双回退入口和两槽 CRC 日志<br>依据 · 更新回读已通过，5907 与 5908 均通过 CRC | 延续外置菜单、回读与日志校验<br>验收 · 检查新快照序号和选中的内核，回退保留 V2 |

## 9. 外部 USB

| 项目 / Dell 状态 | Yoga 实现与源码 | 7455 差异和依据 | 下一步和验收 |
| --- | --- | --- | --- |
| **USB-C 直连硬盘盒读取**<br>已验证 | 经通用 USB 栈读取外置 SSD<br>[usb3-throughput.md](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/docs/zh-CN/usb3-throughput.md#L9) | 左侧中间口直连 152D:0583，使用 BOT 专用路径<br>依据 · usb_msc.c，快照5908 端口 2 根读取 26472 次零错误 | 保留磁盘控制器独占权<br>验收 · 对照磁盘读取和错误计数 |
| **通用 xHCI 主机**<br>待接入 | DWC3 桥接 AppleUSBXHCI<br>[X1EUsbXhci.cpp](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/tools/stage1-kc/native-usb/X1EUsbXhci.cpp#L1237) | 现有控制器直接服务硬盘盒，未发布通用 USB 设备树<br>依据 · YogaUsbTransport.cpp、xhci.c | 核对本机系统的 USB 主机类接口和内核依赖<br>验收 · 在独立控制器上枚举普通 USB 设备 |
| **USB 控制器 DMA 隔离**<br>待接入 | 切换 SMMU 路径前先停控制器<br>[X1EUsbXhci.cpp](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/tools/stage1-kc/native-usb/X1EUsbXhci.cpp#L1782) | 磁盘控制器运行时不能接管或复位<br>依据 · xhci.c 初始化会复位主机 | 从板级资源表核实独立端口的流 ID 和映射<br>验收 · 检查 DMA 故障与磁盘并发读取 |
| **第二个 USB-C 口**<br>硬件不同 | 三个 DWC3 主机各有独立地址和流 ID<br>[X1EUsbXhci.cpp](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/tools/stage1-kc/native-usb/X1EUsbXhci.cpp#L62) | 靠屏幕的 C 口接 SS0，磁盘口接 SS1<br>依据 · x1-dell-thena.dtsi，README.md | 核对 SS0 的供电、时钟和端口归属<br>验收 · 验证空闲口正反插及热拔插 |
| **USB-A 主机**<br>硬件不同 | 三路主机表未覆盖 Dell 的多口控制器<br>[X1EUsbXhci.cpp](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/tools/stage1-kc/native-usb/X1EUsbXhci.cpp#L62) | A 口接 0x0A400000 独立多口控制器<br>依据 · porting.toml、hamoa.dtsi、x1-dell-thena.dtsi | 核对控制器、中继器及 PHY 状态<br>验收 · 以 USB-A 鼠标和存储设备验证独立枚举 |
| **USB 集线器与正反插**<br>待接入 | 双集线器可枚举，USB 2 分址偶发问题待查<br>[usb3-orientation.md](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/docs/zh-CN/usb3-orientation.md#L21) | 直连磁盘路径不处理集线器拓扑<br>依据 · usb_msc.c，Win PnP 历史 05E3:0626 和 05E3:0610 | 接入通用主机栈后区分高速与超高速分支<br>验收 · 正反插时核对拓扑、速率和设备重连 |

## 10. USB4 与雷电

| 项目 / Dell 状态 | Yoga 实现与源码 | 7455 差异和依据 | 下一步和验收 |
| --- | --- | --- | --- |
| **Type-C 模式与端口交接**<br>硬件不同 | USB4 默认关闭，按协商结果接管并归还端口<br>[architecture.md](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/docs/zh-CN/architecture.md#L58) | 两个 C 口的连接器和重定时器需单独建表<br>依据 · x1-dell-thena.dtsi，Win PnP 存在 UCM | 只读关联两个连接器、方向和重定时器<br>验收 · 检查协商与释放，保持磁盘口不变 |
| **USB4 主机路由器**<br>待接入 | 三口实测主机路由器控制读与发现<br>[benchmarks.md](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/docs/zh-CN/benchmarks.md#L102) | 尚无 Dell 路由器与 NHI 驱动<br>依据 · board.toml 未纳入 USB4 驱动 | 核实固件归属、NHI 资源和电源域<br>验收 · 先只读列出路由器身份与端口状态 |
| **PCIe 隧道与外接 NVMe**<br>待接入 | ASM246x 经 PCIe 隧道发布外置 SSD<br>[architecture.md](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/docs/zh-CN/architecture.md#L61) | 已使用的 JMicron 盒走 USB BOT，未验证隧道<br>依据 · usb_msc.c，Win PnP 152D:0583 | 在独立端口接入路由发现、隧道和 NVMe 块设备<br>验收 · 使用 USB4 盒验证链路、只读吞吐和断链回收 |
| **USB 3 隧道**<br>上游待验证 | 明确列为暂未支持<br>[architecture.md](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/docs/zh-CN/architecture.md#L64) | 当前只有原生 USB 直连路径<br>依据 · YogaUsbTransport.cpp | 区分原生 USB 与经路由器转发的 USB<br>验收 · 通过路由器和下游拓扑确认真实传输路径 |
| **跨主机 XDomain 发现**<br>待接入 | 已与 Mac 双向发现对端服务<br>[benchmarks.md](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/docs/zh-CN/benchmarks.md#L102) | 缺少主机路由器和跨域服务层<br>依据 · board.toml 未集成 XDomain | 主机路由可用后接入服务发现<br>验收 · 核对两端服务列表及断开后的注销 |
| **ThunderboltIP 直连网络**<br>待接入 | 与 M1 Max Mac 单流发送实测 17.1 Gbps<br>[benchmarks.md](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/docs/zh-CN/benchmarks.md#L88) | 现有占位网口没有雷电传输通道<br>依据 · YogaEthernet.cpp | 接入跨域流控、分片重组和独立网络接口<br>验收 · 双机互通、双向测速，另验共享上网 |

## 11. 内置存储与读卡器

| 项目 / Dell 状态 | Yoga 实现与源码 | 7455 差异和依据 | 下一步和验收 |
| --- | --- | --- | --- |
| **内置 NVMe 识别**<br>待接入 | 经 PCIe 枚举与 NVMe Identify 获取设备信息<br>[X1ENVMeProbe.cpp](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/tools/stage1-kc/native-nvme/X1ENVMeProbe.cpp#L330) | 内置盘使用 PCIe6a，当前移植排除该控制器<br>依据 · x1-dell-thena.dtsi、DellWifi.h | 离线核对 PCIe6a 资源和 Identify 解析<br>验收 · 使用模拟响应验证容量与扇区大小 |
| **NVMe 卷与写保护**<br>待接入 | 在提交写命令前核对 GPT 分区白名单<br>[X1ENVMeBlock.cpp](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/tools/stage1-kc/native-nvme/X1ENVMeBlock.cpp#L684) | 内盘写入未开放，不能继承 Yoga 分区许可<br>依据 · README.md 明确保护内置盘 | 用离线镜像验证只读 GPT 解析和写入拒绝<br>验收 · 模拟越界、损坏分区表和非目标盘，全程不写实盘 |
| **SD 读卡器**<br>硬件不同 | 存储清单未列原生 SDHCI 驱动<br>[architecture.md](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/docs/zh-CN/architecture.md#L40) | 板载 SDHC2 使用四位总线与 GPIO71 卡检测<br>依据 · Win PnP SDHost，x1-dell-thena.dtsi | 按 Dell 板级描述核对卡检测、电源和时钟<br>验收 · 验证空槽、插拔与测试卡只读校验 |

## 12. 散热与风扇

| 项目 / Dell 状态 | Yoga 实现与源码 | 7455 差异和依据 | 下一步和验收 |
| --- | --- | --- | --- |
| **SoC 温度采样**<br>已验证 | TSENS 汇总多组传感器<br>[X1ETsens.h](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/tools/stage1-kc/native-display/X1ETsens.h#L2) | Dell 已读取结温并记录峰值<br>依据 · DellSensors.h，快照5908 峰值 64.2 °C | 保留原始采样和传感器有效性标记<br>验收 · 对比空闲与负载下的温度走势 |
| **EC 温度上报**<br>已验证 | 联想 IT8987 使用地址 0x76<br>[X1EYogaEC.h](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/tools/stage1-kc/native-display/X1EYogaEC.h#L2) | Dell EC 地址 0x3B，主通道用结温，辅助通道为估算<br>依据 · DellEc.h，快照5908 STMP 成功 1739 次、失败 0 次 | 区分实测结温与估算板温<br>验收 · 核对各通道编码和 EC 返回状态 |
| **风扇转速与自动调节**<br>部分可用 | 提供 IT8987 双风扇控制及自动模式恢复<br>[X1EYogaEC.h](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/tools/stage1-kc/native-display/X1EYogaEC.h#L264) | Dell 由 EC 控制，RFAN 可读，转速单位还需校准<br>依据 · DellEc.h，快照5908 RFAN 成功 1739 次、失败 0 次 | 保留固件自动控制，核实 RFAN 单位和无效码<br>验收 · 对照可听转动变化、温度与原始读数 |
| **温度与频率联动**<br>部分可用 | 按 TSENS 采样调节频率<br>[X1EGopDisplay.cpp](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/tools/stage1-kc/native-display/X1EGopDisplay.cpp#L1911) | 已有热保护与性能观测，持续调频效果待测<br>依据 · DellSafety.h、YogaTelemetry.h | 结合真实负载分析温度和有效频率，沿用统一安全配置<br>验收 · 比对负载、温升、频率和保护事件时间线 |

## 13. 电池与充电

| 项目 / Dell 状态 | Yoga 实现与源码 | 7455 差异和依据 | 下一步和验收 |
| --- | --- | --- | --- |
| **电量及充电状态**<br>待接入 | ADSP GLINK 访问 PMIC 电池管理器<br>[X1EBattery.h](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/tools/stage1-kc/native-display/X1EBattery.h#L2) | 板级存在 PMIC GLINK，电池消息通路待核实<br>依据 · Win PnP Battery，x1-dell-thena.dtsi | 只读核对服务、单位、交流供电与充放电状态<br>验收 · 对照接电和电池供电时的状态及容量 |
| **系统电池界面**<br>待接入 | 通过 IOPMPowerSource 发布 AppleSmartBattery<br>[X1EGopDisplay.cpp](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/tools/stage1-kc/native-display/X1EGopDisplay.cpp#L3033) | 尚无对应的系统电源对象<br>依据 · board.toml、YogaPlatform.h | 接入电源对象、状态通知与容量属性<br>验收 · 对照菜单栏、系统信息和 pmset 读数 |
| **充放电功率和剩余时间**<br>待接入 | 根据单位、符号及历史状态估算时间<br>[X1EBatteryPolicy.h](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/tools/stage1-kc/native-display/X1EBatteryPolicy.h#L178) | 本机原始电流、电压和功率单位未确认<br>依据 · YogaPlatform.h 未接入电池速率估算 | 采集实际单位并离线回放充放电转换<br>验收 · 核对零功率、未知值和电源切换后的估算 |
| **电池健康与最大容量**<br>待接入 | 实测可读健康状态与最大容量<br>[benchmarks.md](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/docs/zh-CN/benchmarks.md#L122) | 尚无设计容量、满充容量和健康属性的实机值<br>依据 · Win PnP 仅确认 Battery 类设备 | 核对设计容量与满充容量单位，保留未知态<br>验收 · 对照固件报告和系统电池健康页 |
| **80% 充电上限**<br>待接入 | powerd 实测下发 80% 停充和 75% 恢复<br>[benchmarks.md](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/docs/zh-CN/benchmarks.md#L122) | Dell 固件是否接受相同指令尚无证据<br>依据 · board.toml 未集成充电策略驱动 | 先只读核实固件能力，离线模拟策略交互<br>验收 · 核对策略回读和恢复默认流程，未确认前不下发 |
| **能耗历史曲线**<br>上游待验证 | PowerLog 已记录短期数据，全天曲线待验<br>[benchmarks.md](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/docs/zh-CN/benchmarks.md#L122) | 尚无连续的电池状态数据源<br>依据 · YogaPlatform.h 未发布电池属性 | 验证状态事件到 PowerLog 的传递<br>验收 · 对照系统电量历史与实际供电变化 |

## 14. 睡眠与电源

| 项目 / Dell 状态 | Yoga 实现与源码 | 7455 差异和依据 | 下一步和验收 |
| --- | --- | --- | --- |
| **系统睡眠**<br>上游待验证 | 提供 s2idle 补丁，完整睡眠验收待完成<br>[0038-x1e-s2idle-system-sleep.patch](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/patches/xnu-x1e/0038-x1e-s2idle-system-sleep.patch#L28) | 配置显式关闭睡眠，外置磁盘需先具备挂起恢复能力<br>依据 · board.toml 的 sleep-disabled 为 1 | 梳理磁盘、EC 和输入设备的挂起顺序<br>验收 · 先离线验证挂起失败时的设备恢复流程 |
| **合盖唤醒及唤醒原因**<br>待接入 | 含额外深睡补丁的测试内核有合盖恢复记录<br>[benchmarks.md](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/docs/zh-CN/benchmarks.md#L40) | 尚无本机合盖事件和唤醒来源闭环<br>依据 · board.toml 关闭睡眠 | 识别盖传感器、唤醒中断和恢复回调<br>验收 · 核对唤醒原因、输入恢复与磁盘读取连续性 |
| **关机**<br>待实测 | 平台关机分支调用 PSCI SYSTEM_OFF<br>[0002-x1e-psci-halt-and-reset-after.patch](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/patches/xnu-x1e/0002-x1e-psci-halt-and-reset-after.patch#L113) | 已实现日志收尾和断电请求，实际断电仍需观察<br>依据 · YogaPlatform.h，快照5908 结束类型为 1 | 区分正常关机请求和重启失败回退<br>验收 · 核对关机标记、实际断电和下次读取完整性 |
| **重启**<br>部分可用 | 平台重启分支调用 PSCI SYSTEM_RESET<br>[0002-x1e-psci-halt-and-reset-after.patch](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/patches/xnu-x1e/0002-x1e-psci-halt-and-reset-after.patch#L127) | 确认收到重启请求，固件是否实际复位尚待确认<br>依据 · YogaPlatform.h，快照5908 PE 类型 1、reset_features=0 | 关联请求标记与下一次运行记录<br>验收 · 确认无须手动按电源键即可完成复位 |

## 15. 音频

| 项目 / Dell 状态 | Yoga 实现与源码 | 7455 差异和依据 | 下一步和验收 |
| --- | --- | --- | --- |
| **ADSP 启动**<br>待接入 | 由 UEFI 精简版切换至完整 ADSP<br>[X1EAdspPas.h](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/tools/stage1-kc/native-display/X1EAdspPas.h#L8) | 需配对 Dell 固件与拓扑文件<br>依据 · Win PnP 有 Audio DSP，proprietary-files.txt 中 ADSP 两项待登记 | 核对固件摘要、保留内存和现有 DSP 状态<br>验收 · 确认 DSP 就绪并收到 GLINK 服务公告 |
| **AudioReach 音频路由**<br>待接入 | 通过 GPR 配置播放和录音图<br>[X1EAudioReach.c](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/tools/stage1-kc/native-audio/X1EAudioReach.c#L3) | 音频子图编号取决于 Dell 板级拓扑<br>依据 · porting.toml 的 audio 区要求核对 adsp_dtbs.elf | 按 Dell 拓扑核对前端、后端与流编号<br>验收 · 分别开启和释放播放、录音通路，核对 DSP 应答 |
| **内置四扬声器**<br>待接入 | 按 SoundWire 设备编号区分高低音<br>[X1EAudioEngine.h](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/tools/stage1-kc/native-audio/X1EAudioEngine.h#L1063) | 四颗 WSA8845 分布在 swr0 和 swr3<br>依据 · x1-dell-thena.dtsi 中左右各有低音与高音单元 | 核对端口映射、复位线与供电后再使能功放<br>验收 · 依次低音量试听四个单元，确认左右和分频 |
| **功放供电与恢复**<br>待接入 | 按电池串数设置功放供电保护<br>[X1EWsaSupply.h](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/tools/stage1-kc/native-audio/X1EWsaSupply.h#L7) | Dell 功放保护参数尚未核实<br>依据 · x1-dell-thena.dtsi 列出功放电源，未给出整机欠压阈值 | 读取功放属性与故障寄存器，保留原有保护<br>验收 · 切换电池和外接电源，检查失声及恢复情况 |
| **内置双麦克风**<br>待接入 | VA DMIC0 和 DMIC1 采集<br>[X1EAudioEngine.h](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/tools/stage1-kc/native-audio/X1EAudioEngine.h#L955) | Dell 也使用 VA 通路，通道顺序待核<br>依据 · x1-dell-thena.dtsi 指定 dmic01 和 4.8 MHz 麦克风时钟 | 核对偏置、时钟和 VA 录音通路<br>验收 · 授权后分别验证双通道音量与静音 |
| **CoreAudio 设备**<br>待接入 | 通过 HAL 插件提供输入与输出<br>[X1EAudioPlugIn.c](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/tools/stage1-kc/native-audio/hal/X1EAudioPlugIn.c#L3) | 未部署 Dell 音频服务与配套插件<br>依据 · porting.toml 的 audio 组件为空 | 对接音频缓冲区并注册真实输入输出端点<br>验收 · 系统设置可选设备，边播边录无中断 |
| **3.5 毫米耳麦插孔**<br>硬件不同 | Yoga 音频引擎覆盖外放和内置麦克风<br>[X1EAudioEngine.h](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/tools/stage1-kc/native-audio/X1EAudioEngine.h#L3) | Dell 另有 WCD9385 编解码器<br>依据 · x1-dell-thena.dtsi 指定 swr1 播放和 swr2 录音 | 新增 WCD9385 驱动、插拔检测和耳麦路由<br>验收 · 分别插拔耳机与耳麦，验证输出切换和外接麦克风 |

## 16. 相机与隐私

| 项目 / Dell 状态 | Yoga 实现与源码 | 7455 差异和依据 | 下一步和验收 |
| --- | --- | --- | --- |
| **前置彩色相机**<br>硬件不同 | OV02C10 经 CCI1 和 CSIPHY4 取流<br>[X1ECamera.cpp](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/tools/stage1-kc/native-camera/X1ECamera.cpp#L3) | Dell 前置驱动配置为 OV02E10<br>依据 · Win PnP QCOM0C06 配套 INF 标注 OV02E10，注册表为 ov02e | 先核实传感器 ID、供电、时钟与 MIPI 通道<br>验收 · 在明确授权后验证测试图的方向、颜色和帧序 |
| **镜头遮挡与指示灯**<br>待接入 | GPIO99 感知开关，GPIO110 控制指示灯<br>[X1ECameraHw.h](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/tools/stage1-kc/native-camera/X1ECameraHw.h#L99) | Dell 有镜头滑盖，未确认电气检测或断电联动<br>依据 · x1-dell-thena.dtsi 标注灯控 GPIO110，滑盖见 Dell 用户手册 | 核对滑盖检测能力，验证指示灯与采集联动<br>验收 · 开关滑盖并停止取流，确认遮挡效果及灯态 |
| **应用取流**<br>待接入 | CMIO 扩展已在 Photo Booth 和 FaceTime 预览<br>[benchmarks.md](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/docs/zh-CN/benchmarks.md#L123) | Dell 尚无相机帧提供给 CMIO<br>依据 · Win PnP 有 Spectra 695 和 MipiCsi，macOS 驱动尚未接入 | 适配帧格式、相机授权及停流流程<br>验收 · 授权应用可预览，撤销授权后不再交付画面 |
| **辅助相机与红外**<br>上游待验证 | 公开取流代码仅覆盖前置彩色相机<br>[X1ECamera.cpp](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/tools/stage1-kc/native-camera/X1ECamera.cpp#L3) | Dell 辅助传感器配置指向 HM1092<br>依据 · Win PnP 的 QCOM0C99 对应 HM1092 扩展 INF | 独立核实辅助通路、用途和隐私控制<br>验收 · 核对传感器身份，确认未授权时无采集或补光 |

## 17. 传感器

| 项目 / Dell 状态 | Yoga 实现与源码 | 7455 差异和依据 | 下一步和验收 |
| --- | --- | --- | --- |
| **传感器服务**<br>待接入 | 通过 ADSP FastRPC 启动传感器服务<br>[X1EFastRpcCore.c](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/tools/stage1-kc/native-display/X1EFastRpcCore.c#L3) | Dell 有显示屏和键盘两组传感器节点<br>依据 · Win PnP 枚举两组 All-Ways Aware 设备 | 核对 Dell 传感器配置并查询服务清单<br>验收 · 记录各节点支持的传感器类型和事件到达情况 |
| **环境光采样**<br>待接入 | 通过 HID 向 macOS 上报照度与色温<br>[X1EAmbientLight.h](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/tools/stage1-kc/native-display/X1EAmbientLight.h#L3) | Dell 光感型号与校准值待确认<br>依据 · Win PnP 有显示屏传感器平台，未确定独立光感型号 | 查询 ambient_light 服务并核对单位和校准<br>验收 · 明暗交替时核对照度、色温及采样时间 |
| **人体存在感知**<br>上游待验证 | 传感器代码查询 proximity 服务<br>[X1ESensors.h](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/tools/stage1-kc/native-display/X1ESensors.h#L526) | Dell 独立枚举人体存在传感器，协议待核<br>依据 · Win PnP 有 Qualcomm Human Presence Sensor | 核对事件来源及权限，区分接近与人体存在<br>验收 · 经授权测试靠近和离开，仅核对状态变化 |

## 18. 视频

| 项目 / Dell 状态 | Yoga 实现与源码 | 7455 差异和依据 | 下一步和验收 |
| --- | --- | --- | --- |
| **Iris 视频引擎**<br>待接入 | 加载 qcvss8380.mbn 并初始化 HFI<br>[X1EVpu33Engine.h](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/tools/stage1-kc/native-video/X1EVpu33Engine.h#L13) | Dell 板级固件和视频专用内存待接入<br>依据 · x1e80100-dell-latitude-7455.dts 指定 Dell Iris 固件 | 核实固件摘要、电源域、SMMU 与保留内存<br>验收 · 检查 HFI 初始化应答和会话资源释放 |
| **硬件编码**<br>待接入 | VideoToolbox 支持 H.264 和 HEVC 硬编<br>[x1e_vt_encoderd.mm](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/tools/stage1-kc/native-video/daemon/x1e_vt_encoderd.mm#L7) | Dell 缺少视频引擎和编码服务<br>依据 · hamoa.dtsi 定义 Iris，proprietary-files.txt 固件待核 | 连接编码服务和视频帧缓冲区<br>验收 · 分别编码测试片，回放核对画面、时间戳与硬件计数 |
| **硬件解码**<br>待接入 | 支持 H.264、HEVC、VP9 和 AV1 硬解<br>[X1EVtDecoder.h](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/tools/stage1-kc/native-video/daemon/X1EVtDecoder.h#L31) | Dell 尚无硬件解码实测<br>依据 · hamoa.dtsi 列出 Iris 内存与两条 SMMU 流 | 接入解码会话并区分硬件处理与软件回退<br>验收 · 逐格式播放测试片，核对解码帧、画面和硬件活动 |

## 19. NPU

| 项目 / Dell 状态 | Yoga 实现与源码 | 7455 差异和依据 | 下一步和验收 |
| --- | --- | --- | --- |
| **CDSP 启动**<br>待接入 | 加载 CDSP 固件并建立 GLINK 通道<br>[X1ECdspPas.h](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/tools/stage1-kc/native-cdsp/X1ECdspPas.h#L3) | 需配对 Dell CDSP 固件及设备树<br>依据 · Win PnP 有 Compute DSP，proprietary-files.txt 的 CDSP 项待登记 | 核对固件摘要、保留内存、启动及复位状态<br>验收 · 确认冷启动和重启后 CDSP 服务均可用 |
| **FastRPC 与内存映射**<br>待接入 | 通过 FastRPC 和 SMMU 共享缓冲区<br>[X1ECdspService.cpp](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/tools/stage1-kc/native-cdsp/X1ECdspService.cpp#L3) | Dell 未接入计算服务和用户态通信<br>依据 · x1e80100-dell-latitude-7455.dts 启用 remoteproc_cdsp | 核对计算域流标识和缓冲区所有权<br>验收 · 以合成数据往返校验内容，检查解除映射后的资源回收 |
| **Hexagon 计算加速**<br>待接入 | 可选 Metal 计算卸载，实测部分任务获益<br>[npu.md](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/docs/zh-CN/npu.md#L14) | Dell 同系列 NPU 未接入 macOS<br>依据 · Win PnP 识别 X1E80100 Hexagon NPU | 先验证独立计算任务，再与 GPU 对照<br>验收 · 固定输入比对结果、耗时和实际 NPU 调度次数 |
| **自动启动与文本识别**<br>上游待验证 | 延后启动后通过识别复测，复位原因未明<br>[npu.md](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/docs/zh-CN/npu.md#L24) | Dell 没有相同启动顺序的稳定性证据<br>依据 · proprietary-files.txt 的 CDSP 固件仍待核对 | 按服务就绪状态验证启动依赖，保留系统回退路径<br>验收 · 对照冷启动、重启和服务失败时的识别结果 |

## 20. 系统服务

| 项目 / Dell 状态 | Yoga 实现与源码 | 7455 差异和依据 | 下一步和验收 |
| --- | --- | --- | --- |
| **Apple 账户与后台服务**<br>待实测 | 针对缺失服务和用户态初始化提供辅助组件<br>[absentd.c](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/tools/stage4-absentd/absentd.c) | 可用本地账户，不能据此确认 Apple 服务<br>依据 · 快照5908 authd 与 AKS 记录，机主本地登录 | 先做本地账户和钥匙串回归，联网后再查服务状态<br>验收 · 账户界面、钥匙串、正常应用登录分别核实 |
| **移动应用兼容**<br>上游待验证 | 社区报告可下载但启动受阻<br>[README.md](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/README.md#L75) | 未验证 iOS 或 iPadOS 应用<br>依据 · 上游 #19，本机无测试记录 | 保留在兼容性清单，独立于普通 macOS 应用<br>验收 · 仅按官方支持范围核对安装及启动结果 |

### 其他板级来源

[Dell 7455 镜头滑盖](https://www.dell.com/support/manuals/en-us/latitude-14-7455-laptop/latitude-7455-owners-manual/using-the-privacy-shutter?guid=guid-332cbe2e-8e5d-4fb6-980b-5c25ec2484eb&lang=en-us) · [同型号 Linux 触屏与固件记录](https://github.com/mcclory/ubuntu-latitude-7455) · [另一台 7455 的适配分支](https://github.com/qw-dmz/Snapdragon-Hackintosh/tree/7b153c771e2c553bc737bcb74663f21211907ab9) · [Yoga 设备树生成器](https://github.com/sqlsec/Snapdragon-Hackintosh/blob/e1ce8a02346cedc916cbd1c2065c2161aee63696/tools/stage1-kernel/build_x1e_adt.py)

只作技术对照，移植时逐文件核对许可、版本和板级资源。此表不包含第三方固件、账户或日志原文。
