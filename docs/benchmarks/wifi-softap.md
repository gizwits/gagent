# Wi-Fi SoftAP

[返回基准索引](../benchmarks.md)

## 对照条件

同一块板在两版固件之间复用。两版均为 AP-only，信道 6、20 MHz、WPA2-PSK／CCMP、PMF 可用且非强制，最多一台客户端。AP 地址为 `192.168.4.1/24`，提供 DHCPv4，并在 UDP `45550` 原样回显 16 字节请求。自研版使用固定 C3／C2 无线归档和 AP Authenticator／DHCP Server 源码。ESP-IDF 对照以官方 v6.0.1 `linux/arm64` 固定容器构建，平台摘要为 `sha256:622e2c779f855334d1ec093eafc3b767e4a70fec2b7bfaa63863a80a782af7b7`。 [内核实现](../../kernel/README.md#c3-wi-fi-softap) · [ESP-IDF 对照](../../comparators/esp-idf/README.md#wi-fi-softap)

| 板卡 | 应用 CPU | 晶振 | Flash | 应用 UART |
| --- | ---: | ---: | --- | ---: |
| 4 MiB ESP8684-DevKitC-02（C2 ECO4） | 120 MHz | 26 MHz | DIO 30 MHz | 74880 8N1 |
| 4 MiB ESP32-C3-DevKitC-02U（C3，外置天线） | 80 MHz | 40 MHz | DIO 40 MHz | 115200 8N1 |

两板的 ESP-IDF 二级引导均使用 80 MHz。Mac 全程保持原网络，通过 USB 串口烧录和采集。两板的功能复核使用同一部 iPhone，性能差值按同板计算。

## Flash

覆盖的 4 KiB 擦除扇区取各烧录段的并集。ESP-IDF 的三个段从 `0x0`、`0x8000`、`0x10000` 分别写入 bootloader、分区表和应用。自研合并镜像从 `0x0` 写入。ESP-IDF 的 factory 分区容量为 1 MiB。表中仅统计正式镜像覆盖的扇区。

| 板卡 | 实现 | 应用或合并镜像（B） | 写入合计（B） | 擦除扇区 | 占用（KiB） | 擦除上界 |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| C2 | 自研内核 | 370,396 | 370,396 | 91 | 364 | `0x5b000` |
| C2 | ESP-IDF | 526,976 | 547,104 | 135 | 540 | `0x91000` |
| C3 | 自研内核 | 441,400 | 441,400 | 108 | 432 | `0x6c000` |
| C3 | ESP-IDF | 629,200 | 650,864 | 160 | 640 | `0xaa000` |

自研版在 C2 少占 176 KiB（32.6%），在 C3 少占 208 KiB（32.5%）。 [各段写入范围与镜像摘要](../data/wifi-softap-verification.txt)

## 复位到 AP 就绪

时间单位为 ms，括号内为最小值至最大值。`EN` 到口令提交、口令提交到 `AP_READY` 分别列出各段的中位数。

| 板卡 | 实现 | 正式试次通过 | `EN` 到 `AP_READY` | `EN` 到口令提交 | 口令提交到 `AP_READY` |
| --- | --- | ---: | ---: | ---: | ---: |
| C2 | 自研内核 | 10/10 | 448.354（447.482–451.294） | 36.626 | 411.588 |
| C2 | ESP-IDF | 10/10 | 460.264（459.427–462.392） | 260.429 | 199.905 |
| C3 | 自研内核 | 10/10 | 550.228（548.952–552.644） | 47.180 | 503.135 |
| C3 | ESP-IDF | 10/10 | 426.664（425.732–435.380） | 215.079 | 211.135 |

C2 上自研版中位数早 11.9 ms，C3 上 ESP-IDF 早 123.6 ms。两块板上自研版都较早到达口令提示，ESP-IDF 从提交口令到 AP 就绪所用时间较短。 [40 次逐次计时样本](../data/wifi-softap-timing.csv)

## 空载 RAM

每版在 AP 就绪后约 1 秒取得 3 个有效诊断样本，同一组的读数一致。链接预留、受管堆、占用和空闲的单位为 B。

| 板卡 | 实现 | 链接静态或预留 | 受管主堆容量 | 可立即分配 | 最大空闲块 | 运行时主 SRAM 占用 |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| C2 | 自研内核 | 175,968（含堆） | 106,496 | 70,928 | 70,768 | 105,040 |
| C2 | ESP-IDF | 70,396（静态） | 188,544 | 121,128 | 120,832 | ≈137,812 |
| C3 | 自研内核 | 204,048（含堆） | 131,072 | 96,384 | 96,224 | 107,664 |
| C3 | ESP-IDF | 93,090（静态） | 295,680 | 228,936 | 114,688 | ≈159,834 |

自研版在 C2 少占约 32.0 KiB 主 SRAM，在 C3 少占约 50.9 KiB。ESP-IDF 的受管堆覆盖范围更大，在 C2 和 C3 可立即分配的堆分别多 49.0 KiB 和 129.4 KiB。四组报告的 RTC 堆容量和空闲均为 0 B。C3 ESP-IDF 另有 60 B 静态 RTC SLOW。 [12 次逐次 RAM 样本](../data/wifi-softap-ram.csv)

## iPhone 复核与原固件恢复

两块板的四组正式镜像均在最后一次计时后完成 WPA2 接入、DHCPv4 和 UDP 往返。同一部 iPhone 四次都取得 `192.168.4.2`。每次 UDP 的源端口和 16 字节 nonce 均与对应板端记录一致。

C2 的 `[0,0x91000)`（593,920 B）和 C3 的 `[0,0xaa000)`（696,320 B）均已恢复。两块板写回后整段回读均与其各自的两份原始备份逐字节一致。C2 原应用输出 `ready`，C3 原应用输出 `hello world`。 [双方回包与恢复记录](../data/wifi-softap-verification.txt)

## 方法与复测

1. 确认板卡、ROM 芯片 ID 和 4 MiB Flash。对本轮所有写入的最高擦除上界做两次完整读回，逐字节比较备份。按镜像摘要及写入段清单烧录和校验。结束后写回原备份，逐字节核对整个受影响区域，并复位确认原应用。
2. 两版正式镜像各做 10 次独立 `EN` 复位。`c3tool` 先拉低 `EN` 100 ms 并清空 UART，采用同一个 Mac 单调时钟，从请求释放 `EN` 到收到 `WIFI AP_READY` 的首字节。标记在 AP 启动、DHCP Server 就绪且 UDP 端口绑定后输出。相同长度的临时口令在收到提示时自动经 UART 提交。起点到提交也单独记录。这里的时间包括启动与主机串口交互，手机扫描发现、关联和发包另做功能复核。
3. 两版使用独立诊断镜像，各做 3 次无客户端复位。在 `AP_READY` 后约 1 秒记录空闲堆、最大空闲块和受管堆容量。采样前发生客户端关联或租约活动时舍弃该 RAM 读数，并保留试次。自研诊断镜像相对正式版在 C2 增 144 B、C3 增 160 B，ESP-IDF 两板各增 384 B。链接报告的主 SRAM 预留和覆盖扇区数均与各自正式版一致，采样本身的动态堆分配为 0 B。
4. 正式计时加 `--hold-last`，在最后一次 `AP_READY` 后保持串口采集并用同一部 iPhone 复核。关联后使用自动 IPv4，核对板端 DHCP 租约。用 a-Shell mini 发送随机 16 字节，对比回包来源、长度和完整 nonce。客户端复核不参与时序汇总。

自研运行时占用 = 链接主 SRAM 预留（含固定堆）− 实测空闲堆。ESP-IDF 估算占用 = 链接静态主 SRAM + 受管内部堆已用量，其中 RTC 堆已用量单独扣除。主 SRAM 总量取 C2 的 256 KiB 和 C3 的 384 KiB。可立即分配的堆和最大空闲块单列，尚未交给分配器的 SRAM 不计作可立即分配。

复建自研版时，使用 [内核说明](../../kernel/README.md#c3-wi-fi-softap) 中的固定工具链与源码，运行 `make -C kernel/wifi softap`。C2 加 `BOARD=esp8684-devkitc-02 FLASH_SIZE_MIB=4`。诊断构建加 `WIFI_DIAG=1`。在 `comparators/esp-idf/` 运行 `./idf.sh build wifi-ap` 和 `./idf.sh build wifi-ap-diag`，C2 在负载名前加 `--target esp32c2`。

在 Mac 本机终端运行采样命令。以下为 C2，C3 使用 `--chip esp32c3 --console-baud 115200`。诊断镜像使用 `wifi-ap-timing --ram --samples 3 "$PORT"`。临时口令只经本机隐藏输入和管道传递。

```sh
cargo build --offline --locked --manifest-path tools/Cargo.toml
PORT=/dev/cu.usbserial-110
(
  saved_tty=$(stty -g) || exit 1
  trap 'stty "$saved_tty"' EXIT
  trap 'exit 1' INT TERM HUP
  stty -echo || exit 1
  printf '临时 WPA2 口令：' >&2
  IFS= read -r ap_password || exit 1
  printf '\n' >&2
  printf '%s\n' "$ap_password"
) | tools/target/debug/c3tool --chip esp32c2 --console-baud 74880 \
      wifi-ap-timing --samples 10 "$PORT"
```
