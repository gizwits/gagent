# C3 Wi-Fi Station 首次连接稳定性

[Wi-Fi Station 基准](wifi-station.md) · [WPA2 加速记录](wifi-wpa2.md)

## 失败阶段

上一轮两个计时镜像各有 7／10 次连通。六次失败均已通过应用扫描并提交密码，随后在等待 `WIFI_EVENT_STA_CONNECTED` 时收到断开事件。该事件在四次握手完成后才发出，因此这六次都没有进入 DHCP。 [上轮记录片段](../recovery/partial/c3-wifi-wpa-sha-timing.csv) · [ESP-IDF v6.0.1 Station 连接阶段](https://docs.espressif.com/projects/esp-idf/en/v6.0.1/esp32c3/api-guides/wifi-driver/station-scenarios.html#esp32-c3-wi-fi-station-connecting-scenario)

| 原因码 | 次数 | 固定版驱动报告的阶段 |
| --- | ---: | --- |
| `2 AUTH_EXPIRE` | 1 | 802.11 认证超时，或收到 AP 发来的同码断开。串口只记录到该码。 |
| `201 NO_AP_FOUND` | 3 | 驱动发起连接时内部扫描未找到目标 AP。应用此前的扫描已找到目标。 |
| `204 HANDSHAKE_TIMEOUT` | 2 | WPA2 四次握手超时。原因码本身无法区分等候第 1 条还是第 3 条 EAPOL。 |

这些原因码能定位连接阶段。当前记录缺少无线报文和热点端证据，具体触发原因仍未确定。 [ESP-IDF v6.0.1 原因码定义](https://docs.espressif.com/projects/esp-idf/en/v6.0.1/esp32c3/api-guides/wifi-driver/station-scenarios.html#wi-fi-reason-code)

## 有限重连

首次连通前，收到原因 `2`、`201` 或 `204` 的断开事件时，沿用已选 AP 和内存凭据重新发起连接。最多重试三次，退避依次为 200、400、800 ms，所有尝试共享 20 s 的首次连接预算。进入重连后，通用连接失败 `205` 可继续使用剩余预算。首次尝试直接返回 `205`、STOP、事件队列溢出、驱动报错或等待超时会结束本轮。首次 `WIFI_EVENT_STA_CONNECTED` 后进入既有 DHCP 流程，之后的断开走既有清理路径。

修订版通过 20 个 QEMU 场景，包含三种原因分别重试、`204 → 205 → 成功`、首次 `205` 终止、连续失败耗尽、退避期间停止或队列溢出、事件超时及驱动报错。新默认镜像增加 256 B，仍覆盖 109 个 4 KiB 扇区。

## 默认镜像复测口径

2026-12-06 的实板对照包括旧默认硬件 SHA 镜像、首版重连镜像和修订版重连镜像。三组共用同一块 4 MiB C3、外置天线、2.4 GHz WPA2-PSK／CCMP 手机热点与快速 ARP，采集默认固件的串口状态。每轮独立释放 EN，从首次连接结果分别统计首尝试成功和含重试的最终 DNS 成功。连接用时由 EN 释放请求计至主机收到 `WIFI DNS_OK` 首字节。 [采集命令](../../kernel/README.md#构建与复测)

## 实板结果

| 默认镜像 | 首次关联成功／复位 | 最终 DNS 成功／复位 | 复位到 DNS，中位数（最小–最大）s |
| --- | ---: | ---: | ---: |
| 旧默认 | 10／10 | 10／10 | 3.080（3.062–3.554） |
| 首版重连 | 9／10 | 9／10 | 3.122（3.094–3.525） |
| 修订版重连 | 10／10 | 10／10 | 3.098（3.075–3.819） |

首版第 6 轮报 `204`，退避 200 ms 后再次连接，又报 `205` 并结束。修订版和旧版本轮都在首尝试成功，实板样本尚无法量化重连的成功率收益。修订版遇到 `204 → 205` 时继续尝试的证据来自 QEMU 故障路径。时延统计仅使用成功轮次。 [实板样本片段](../recovery/partial/c3-wifi-stability-timing.csv)

测试后恢复原固件，Flash 首 `0xa7000` 字节回读与备份逐字节一致。 [镜像摘要、回归与恢复证据](../data/c3-wifi-stability-verification.txt)
