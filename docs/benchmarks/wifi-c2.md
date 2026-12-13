# 4 MiB C2 Wi-Fi Station

[返回基准索引](../benchmarks.md) · [C3 Wi-Fi Station](wifi-station.md)

## 对照条件

2026-12-06 实测。两版在同一块 4 MiB ESP8684-DevKitC-02 上使用 26 MHz 晶振、120 MHz 应用 CPU、30 MHz DIO Flash 和 74880 8N1 应用串口。ESP-IDF 二级引导以 80 MHz 运行。测试复用 C3 验收时的 2.4 GHz WPA2-PSK／CCMP 手机热点。板端扫描并关联指定热点，通过 DHCP 获取 IPv4，向 DHCP option 6 提供的首个 IPv4 解析器发出 `example.com` A 查询并核对 UDP/53 应答。Mac 经 USB 串口提交凭据和采样。自研版沿用 C3 已批准的四份 Wi-Fi／PHY 归档及固定 WPA2、lwIP 源码。ESP-IDF 对照沿用固定摘要的官方 v6.0.1 `linux/arm64` 镜像。 [ESP-IDF 容器与构建入口](../../comparators/esp-idf/README.md)

## 固件与 Flash

| 实现 | ELF（B） | 应用镜像（B） | 烧录文件合计（B） | 4 KiB 扇区 | Flash 占用（KiB） |
| --- | ---: | ---: | ---: | ---: | ---: |
| 自研内核 | 1,058,156 | 371,820 | 371,820 | 91 | 364 |
| ESP-IDF | 6,804,640 | 500,512 | 520,640 | 129 | 516 |

表中自研版为保留 ROM 默认 PTI 的无探针镜像。自研版少写 148,820 B，少覆盖 38 个扇区（152 KiB，约 29%）。ESP-IDF 的 bootloader 和分区表分别为 17,056 B、3,072 B，应用从 `0x010000` 写入。factory 分区配置容量为 1 MiB。 [构建、烧录范围与镜像摘要](../data/c2-wifi-formal-verification.txt)

## 正式启动与联网

保留默认 PTI 后，用两版无探针正式镜像各做 10 次独立 EN 复位。20 次均扫到同一热点。成功样本都完成 WPA2、DHCPv4 和 DNS。驱动就绪列统计全部试次，DNS 列统计完成 DNS 的试次。括号内为最小值至最大值。

| 实现 | 复位到驱动就绪中位数（ms） | 复位到 DNS 中位数（s） | 通过／复位 |
| --- | ---: | ---: | ---: |
| 自研内核 | 85.0（84.2–86.3） | 3.009（2.964–15.033） | 10／10 |
| ESP-IDF | 296.8（294.9–298.0） | 3.013（2.981–3.959） | 8／10 |

自研版驱动就绪中位数早 211.8 ms。成功样本的 DNS 中位数都约为 3.01 s。自研前 9 次首次连接成功，第 10 次因 `204`、`205` 重连两次后成功，仍计入总时延。ESP-IDF 的失败分别发生在第 2 次关联和第 8 次 DHCP。 [正式时序样本（部分字段）](../recovery/partial/c2-wifi-formal-timing.partial.csv)

## DNS 成功后的 RAM

独立诊断镜像各取得 3 个在线样本。每次在 `DNS_OK` 后约 1 秒且仍关联时采样，各版的 3 个读数一致。主 SRAM 总量为 262,144 B（256 KiB）。

| 实现 | 链接静态或预留（B） | 受管堆容量（B） | 可立即分配（B） | 最大空闲块（B） | 运行时占用（B） |
| --- | ---: | ---: | ---: | ---: | ---: |
| 自研内核 | 177,184（含固定堆） | 106,496 | 73,872 | 73,840 | 103,312 |
| ESP-IDF | 71,400（静态段） | 187,536 | 123,664 | 120,832 | ≈135,272 |

自研占用从预留扣除堆空闲，ESP-IDF 用静态段加内部堆已用量估算。两版的 RTC 堆容量和空闲量均为 0 B。自研占用少约 31.2 KiB。ESP-IDF 交给分配器的内存范围更大，应用可立即分配的堆多约 48.6 KiB。自研窗口尾部 13,136 B 与窗口外 71,824 B 尚未纳入堆。

RAM 诊断应用分别增加 112 B 和 336 B，链接主 SRAM 和擦除扇区数均与各自正式版一致，采样函数的额外动态堆分配为 0 B。 [内存诊断样本（部分字段）](../recovery/partial/c2-wifi-formal-ram.partial.csv)

四批结束后恢复了原 Flash。`[0,0x8c000)` 的 573,440 B 回读与两份原始备份逐字节一致，复位后原 `gagents_c2` 再次输出 `ready`。 [恢复核验](../data/c2-wifi-formal-verification.txt)

## 早期实板移植记录

实板确认为 ESP8684H v2.0、26 MHz 晶振、JEDEC `c8 40 16`，Flash 为 4 MiB。自研启动探针通过 10 个 SHA‑1 和 3 个 PBKDF2 已知向量。正式镜像在合成 SSID 探针中到达驱动就绪并完成扫描。

首次正式尝试在终端进程中断前保留了 4 轮。四轮均扫到信道 6 的目标热点，首次连接都在取得 `ASSOCIATED` 前报 `2 AUTH_EXPIRE`。同板同热点的 ESP-IDF 正向探针共 5 次通过 WPA2、DHCP 和 DNS，复位到 DNS 为 2.993–3.356 s。这些探针用于确认板卡和热点具备连通条件。 [探针样本片段](../recovery/partial/c2-wifi-dns-pilots.partial.csv)

| 早期批次 | 完成 DNS／复位 | 驱动就绪中位数 ms | 失败阶段 |
| --- | ---: | ---: | --- |
| 自研，热点重开后 | 0／10 | 85.617 | 6 次关联，4 次扫描 |
| ESP-IDF，热点重开后 | 0／10 | 296.974 | 10 次扫描 |
| ESP-IDF，热点重开前 | 0／10 | 296.919 | 10 次扫描 |

驱动就绪标记在扫描前输出。这些早期批次未获得可比较的联网完成时延，9 条诊断样本也均未采到 DNS 成功后的运行时堆。 [早期时序样本片段](../recovery/partial/c2-wifi-dns-timing.partial.csv) · [早期诊断样本片段](../recovery/partial/c2-wifi-dns-ram.partial.csv)

首版探针确认过认证请求提交，且软件 STA 地址与 eFuse、硬件地址槽一致。其接收钩子被同一目标文件里的直接调用绕过，当时只将故障定位在取得 `ASSOCIATED` 之前。

试验后已恢复原 `gagents_c2` 固件。Flash 首 `0x8b000` 字节回读与两份原始备份逐字节一致，复位后串口再次输出 `ready`。 [构建、诊断及恢复证据](../data/c2-wifi-dns-verification.txt)

## 关联故障诊断

两版 ELF 中的 PHY 初始化数据与 Wi-Fi 驱动电源管理参数逐字节一致。慢时钟回调仍有差异，ESP-IDF 传入实测 Q12，自研传入标称 Q19。此前仅将自研回调改为 Q12 的两次探针均未关联，差异的影响仍待确认。

两版探针按每次连接尝试记录认证发送请求、STA 驱动接收、状态拒绝及超时。ESP-IDF 会省略两条认证日志的格式字符串，探针改按反汇编核验的调用点识别事件，已通过合成样本与串口回放。

同板同热点按 ESP-IDF → 自研 → ESP-IDF 短测，三轮均扫到信道 6 的目标。两轮 ESP-IDF 均在首尝试关联并完成 DNS，从发起认证请求到驱动收到并解码成功响应分别为 4.212 ms 和 4.651 ms。自研的第 1、4 次连接尝试各发起一次开放系统认证请求，两次都在约 1.001 s 后超时，驱动接收入口和解码计数均为零。第 2、3 次连接尝试未发起认证请求，最终报 `2 AUTH_EXPIRE`。

这轮将故障缩到发起开放系统认证请求与 STA 驱动收到认证响应之间，早于 WPA2 四次握手。发送请求计数反映驱动调用，当时未观测空口发送、对端 ACK 或底层接收。ESP-IDF 选择 RTC 慢时钟并填充校准及晶振字段，自研选择 8 MHz 源且两字段为零。这组差异随后进入低功耗时钟对照。

短测结束后已恢复原固件，Flash 首 `0x8b000` 字节回读与两份原始备份逐字节一致，复位后输出 `ready`。 [三轮脱敏样本、构建与恢复核验](../data/c2-wifi-association-diagnostics.txt)

### 低功耗时钟对照

候选用 `WIFI_C2_LP_CLOCK=1` 构建，按 ESP-IDF 将 Wi-Fi 低功耗时钟切到内部 RC 慢时钟并实测 1024 个周期。RTC `STORE1` 保存 Q19 校准值，Wi-Fi 回调将该值转换为 Q12，`STORE4` 保存 26 MHz 晶振频率。71 个对象的离线对照确认改动限于时钟初始化和校准回调。

两组均按自研原版 → 时钟版 → 自研原版测试。首组三轮均未扫到热点。第二组加上两版相同的只读快照，三轮均扫到信道 6，RSSI 为 −43／−45／−43 dBm。两轮原版读回 8 MHz 源、整数分频字段 `0xff`，`STORE1` 与 `STORE4` 均为零。时钟版读回 RTC 慢时钟源、整数分频字段 `0`、`STORE1=0x0037299e`（约 145 kHz）和 `STORE4=0x001a001a`（26 MHz）。

第二组三轮各发起两次认证请求，六次均在约 1.001 s 后超时，STA 驱动接收入口与解码计数均为零。这组时钟改动未恢复关联。实板已确认寄存器写入生效，认证期间是否调用校准回调、底层如何使用校准值仍未观测。两组结束后均逐字节回读原 Flash 并确认原应用启动。 [时钟对照样本、寄存器读数与恢复核验](../data/c2-wifi-lp-clock-diagnostics.txt)

### MAC 层探针

两版探针按 C2 ECO4 ROM 和最终 ELF 离线核对。发送侧尝试将硬件完成与目标认证帧的队列记录对应，接收侧串联 RX 中断、DMA 链头、PP 提交和 STA 认证入口。日志仅保留计数、状态位及匹配结果。

初版 ESP-IDF 探针在首次尝试完成关联和 DNS，DMA、PP 和 STA 驱动均记录到目标认证回包。六次通用 TX 完成中断无法对应到目标认证帧，流程停在首轮校验。修正版改用管理帧缓冲区标记并核对队列、认证类型和双方地址，再读取对应的硬件完成状态（PMD）。

修正版按 ESP-IDF → 自研 → ESP-IDF 短测。前后两个 ESP-IDF 阳性样本均在首个连接尝试完成关联和 DNS，各记录一次目标认证帧队列启用、一次 PMD 码 0 和一次通过 DMA、PP、STA 入口的目标认证响应。首轮官方另保留了一次握手失败的冷启动，其中有 PMD 码 5（ACK 超时）样本。

自研扫到信道 6 的同一热点（−17 dBm）。第 2、4 次连接尝试各命中一次目标认证帧的硬件队列启用路径，约 1.001 s 后认证超时。四次尝试共记录 36 个全队列 TX 超时中断，常规 TX 完成中断和 PMD 读数均为零。接收侧记录了 97 次普通 RX 中断和 95 次 DMA 描述符回调，未在 DMA、PP 或 STA 入口识别到目标认证响应。首次队列启用时，两版采到的 BSSID 检查控制位一致。

当前把排查范围缩到自研版的队列启用至常规 TX 完成之间。全队列 TX 超时无法归到单帧，是否实际发到空口、是否收到 ACK、以及底层过滤的影响仍未确认。辅助的驱动完成回调在官方阳性样本中也未识别目标帧，本轮以已匹配的 PMD 为准。两组均恢复整个 `[0,0x8c000)` 并逐字节回读，复位确认原应用启动。 [两组脱敏样本、镜像与恢复记录](../data/c2-wifi-mac-diagnostics.txt)

### TX PTI 单变量复测

自研候选唯一源码改动是保留 C2 ECO4 ROM 传给共存事件 15 的默认 PTI，原版和候选使用同一只读探针。四轮均扫到同一信道 6 热点，目标队列启用时描述符均匹配。队列 PTI 来自独立的事件 40，四组均为 `0`。

| 同板试次 | 全局默认 PTI 实读 | 目标队列结果 | 目标认证回包 | DHCP／DNS |
| --- | ---: | --- | ---: | --- |
| ESP-IDF 前轮 | `1` | 1 次正常完成，PMD `0` | 1 | 通过 |
| 自研原版 | `0` | 2 次匹配的 type-1 队列超时，未读到正常完成 | 0 | 未到达 |
| 自研 PTI 候选 | `1` | 1 次正常完成，PMD `0`，无 type-1 超时 | 1 | 通过 |
| ESP-IDF 末轮 | `1` | 1 次正常完成，PMD `0` | 1 | 通过 |

保留 ROM 默认 PTI 后，诊断候选在该窗口首尝试关联、获取 IPv4 并收到 DNS 应答。已采样的 CCA、PHY、时钟和中断配置位一致，各队列的动态超时参数随试次变化。候选在该窗口完成一次冷启动。修正随后纳入 C2 默认构建，重建的 C3 Station 镜像与基线逐字节一致。

原 Flash `[0,0x8c000)` 写回后与双备份逐字节一致，复位确认 `gagents_c2` 输出 `ready`。 [四轮脱敏样本、离线回归和恢复核验](../data/c2-wifi-pti-diagnostics.txt)

### C2 与 C3 的无线差异

- **射频规格。** 两颗芯片均支持 2.4 GHz 802.11b/g/n。C2 的 802.11n 为 HT20、MCS0–7，C3 还支持 HT40 和 MCS32。本项目的自研与对照版均显式配置为 20 MHz。 [ESP8684 规格书](https://documentation.espressif.com/esp8684_datasheet_en.pdf#page=41) · [ESP32-C3 规格书](https://documentation.espressif.com/esp32-c3_datasheet_en.pdf#page=53) · [自研 Station](../../kernel/wifi/station.c) · [ESP-IDF 对照](../../comparators/esp-idf/main/wifi.c)
- **晶振与总线。** 本项目的 C2 模组使用 26 MHz 晶振，C3-WROOM-02U 使用 40 MHz。C2 芯片支持 26 或 40 MHz，频率须由软件配置。CPU 由 PLL 供钟时，C2 和 C3 的 APB 时钟分别为 40 和 80 MHz。 [C2 晶振选择](https://documentation.espressif.com/esp8684_datasheet_en.pdf#page=26) · [开发板与模组](../../README.md#esp8684-devkitc-02) · [C3 模组规格书](https://documentation.espressif.com/esp32-c3-wroom-02_datasheet_en.pdf#page=2) · [C2 TRM](https://documentation.espressif.com/esp8684_technical_reference_manual_en.pdf#page=153) · [C3 TRM](https://documentation.espressif.com/esp32-c3_technical_reference_manual_en.pdf#page=197)
- **固定无线库。** ESP-IDF v6.0.1 按目标选取 Wi-Fi 与 PHY 归档。自研的 C2/C3 均选用 `libcore.a`、`libnet80211.a`、`libpp.a`、`libphy.a` 这四类归档，逐份核对的摘要均因目标而异。固定版 C3 `libphy.a` 导出 `phy_bbpll_en_usb`，自研 C3 初始化会调用它。C2 的 PHY 归档无此符号。 [固定版 Wi-Fi 构建](https://raw.githubusercontent.com/espressif/esp-idf/v6.0.1/components/esp_wifi/CMakeLists.txt) · [固定版 PHY 构建](https://raw.githubusercontent.com/espressif/esp-idf/v6.0.1/components/esp_phy/CMakeLists.txt) · [归档摘要](../../kernel/wifi/check_sources.py) · [C3 PHY 初始化](../../kernel/wifi/radio.c)
- **TX PTI 默认值。** C2 ECO4 ROM 的 `hal_init` 向共存回调事件 15 传入默认值 `1`，已联网 C3 基线的 `hal_init` 传入 `0`。固定 ESP-IDF 对照在软件与外部共存均关闭时保留默认值。原自研回调写入 `0`，因此只改变了 C2 的这一默认值。该差异来自 ROM 和最终 ELF 的反汇编，单变量实板对照用于验证它对 TX 超时的影响。 [C2 ECO4 ROM 发布](https://github.com/espressif/esp-rom-elfs/releases/tag/20260528) · [对照配置](../../comparators/esp-idf/sdkconfig.wifi) · [自研共存回调](../../kernel/wifi/os.c) · [C3 联网基线](wifi-station.md)

## 测量口径

- 正式镜像记录应用二进制、写入文件总量和实际覆盖的 4 KiB 擦除扇区。ESP-IDF 的分区预留单列。
- 主机用同一 UART 夹具自动提交凭据，以请求释放 EN 为起点，分别记录 `WIFI DRIVER_READY` 和 `WIFI DNS_OK`。前者在 Wi-Fi 驱动就绪、开始扫描前输出。保留每轮结果及重试记录。
- RAM 取独立诊断镜像的 DNS 成功后样本，主 SRAM 总量按 256 KiB。自研从链接预留扣除通用堆的实测空闲量。ESP-IDF 用链接静态主 SRAM 加受管内部堆的已用量估算，可立即分配的堆单列。
