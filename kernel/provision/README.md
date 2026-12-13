# ESP32-C3 双入口 Wi-Fi 配网

目标为外接 2.4 GHz 天线的 4 MiB ESP32-C3-DevKitC-02U，最低 ROM ECO3。自研固件使用一份镜像。每次复位后通过 UART0 选择 SoftAP 或 BLE，两个入口共用 Security 2 会话、STA 关联、DHCPv4 和失败恢复逻辑。 [官方对照构建](../../comparators/esp-idf/README.md#c3-wi-fi-配网) · [固定 iPhone 客户端](../../tools/ios-provision/README.md)

## 构建

用 Espressif GCC `esp-15.2.0_20251204`、esptool `v5.3.dev3` 和带子模块的 ESP-IDF v6.0.1 源码目录。从仓库根目录运行。

```sh
make -j8 -C kernel/wifi provision \
  CROSS=/path/to/riscv32-esp-elf/bin/riscv32-esp-elf- \
  ESPTOOL=/path/to/esptool IDF_SOURCE=/path/to/esp-idf-v6.0.1
```

产物在 `build/esp32-c3-devkitc-02u/kernel/wifi/provision/`，包含 `provision.bin`、`provision.elf` 和链接 map。合并镜像写到 `0x0`，DIO、40 MHz、4 MiB，擦除上界按 `provision.bin` 大小向上取整到 4096 字节。

## 与 iPhone 的协议

| 端点 | SoftAP HTTP `POST` | BLE 特征 UUID 中的短标识 | 数据 |
| --- | --- | --- | --- |
| 发现与版本 | `/proto-ver` | `FF53` | `netprov-v1.2`、Security 2、补丁版本 1 和 `wifi_prov` 能力。客户端手动输入目标 SSID。 |
| 会话 | `/prov-session` | `FF51` | SRP-6a，3072 位组，SHA-512，双向证明。 |
| 配置与结果 | `/prov-config` | `FF52` | 加密的 Set、Apply、Get Status。取得 DHCPv4 租约并通过 ARP 冲突检查后，状态包含板端 IPv4。 |
| 失败重置 | `/prov-ctrl` | `FF4F` | 加密的失败重置。客户端收到确认后在同一会话重新提交。 |

SoftAP 在 `192.168.4.1:80` 接收请求，以会话 Cookie 跨 TCP 连接保持 Security 2 会话。HTTP 与 DHCP Server 绑定到 AP netif。APSTA 保留 iPhone 所连接的热点，同时由独立 STA netif 关联目标 AP 并取得 DHCP 地址。

BLE 广播服务 `fe8a510c-65b8-4045-b628-5f412c9d88c2`，通过 0x2901 描述符公布端点名，支持 write-with-response 后读取响应及 ATT 长读写。BLE 会话先建立，Apply 后才启动 Wi-Fi STA。C3 共享 PHY 和射频，软件共存在 STA 关联、DHCP 及状态查询阶段维持 BLE 连接。 [乐鑫 C3 共存指南](https://docs.espressif.com/projects/esp-idf/en/v6.0.1/esp32c3/api-guides/coexist.html)

两个入口均沿用官方示例公开的测试用户 `wifiprov`、测试口令 `abcd1234` 和对应 salt/verifier。目标热点凭据在 Security 2 的 AES-256-GCM 通道里传输，IV 采用会话前缀和收发共用的大端计数器。Apply 回应后留出一秒再启动关联，关联预算为 20 秒，DHCP 预算为 15 秒。获取 IPv4 后入口继续提供结果查询。 [固定版官方示例](https://components.espressif.com/components/espressif/network_provisioning/versions/1.4.0/examples/wifi_prov) · [iOS SDK 3.2.0](https://github.com/espressif/esp-idf-provisioning-ios/releases/tag/3.2.0)

解密缓冲和应用中间拷贝在消费后清零。Wi-Fi 驱动禁用 NVS 并选择 RAM 存储，关闭 PMK 缓存，释放的无线堆块在复用前清零。活动连接保留运行所需的 RAM 配置。关联失败、DHCP 超时或断线会清理 STA 网络状态和驱动配置，回读验证 SSID 和密码字段已清零后开放重试。UART 只记录入口、阶段、原因和 DHCP IPv4。

## 链接输入

沿用固定 C3 Station／SoftAP 的 Wi-Fi、PHY、WPA 和 lwIP 输入，以及固定 NimBLE Host、C3 Controller、基带和 ROM 符号。自研链接新增以下两项输入，构建验证修订和归档摘要。 [Wi-Fi 链接边界](../README.md#链接边界) · [NimBLE 链接边界](../ble/README.md#源码与链接输入) · [配网源码检查](check_sources.py)

| 输入 | 用途与固定修订 |
| --- | --- |
| ESP-IDF 随附的 Mbed TLS／TF-PSA-Crypto | `582ff482038db6e4010dbf6f943d97b05ad06ea5`。独立构建 AES、GCM、SHA-512、多精度整数、常数时间及清零例程。构建在固定的模幂窗口之间加入协作式调度调用。SRP 消息、会话和随机数接口由本仓库实现。 |
| C3 `libcoexist.a` | `28761900446e46452e252c46092f54ec52fb4707`，SHA-256 `b7db800eb60d1bf3fb07a5d786b9780090554b4fba3e3069d38e55a8fede0d18`。为 BLE 与 Wi-Fi STA 同时工作提供射频仲裁。OS 适配使用 GAgent 的调度、定时器、同步原语和内存。 |

官方对照使用 ESP-IDF 和 FreeRTOS。GAgent 镜像的启动、协议、网络任务及无线 OS 接口由自研内核运行。首版试验范围为 C3。

## 离线验证

2026-12-07，自研候选为 660264 B，SHA-256 `7d841ed0969b2adedf3130ebe654e7e70298874c1a4a94812d79855dc2c17101`，擦除范围 `[0x0, 0xa2000)`。在独立目录重新构建后 `cmp` 一致。链接预留主 SRAM 278512 B，含 IRAM、数据、BSS、栈、对齐和 BSS 内的 163840 B 无线堆。链接窗口余量为 41760 B，运行时堆余量待实板测量。固定官方候选应用分别为 843168 B（SoftAP）和 1029120 B（BLE），镜像地址、静态 RAM 和独立复建结果见官方对照记录。 [固定官方摘要](../../comparators/esp-idf/provisioning/images.sha256)

- Espressif QEMU 9.2.2 从正式自研镜像启动至 `PROV SELECT`。独立 RV32 夹具用固定测试输入运行一轮 SRP，计算期间另一任务获调度 361 次。日志位于 `build/wifi-provision-regression/provision-boot.log` 和 `build/wifi-provision-regression/srp-qemu/cooperative.log`。
- 官方 protobuf 生成的测试向量与状态机通过 AddressSanitizer 和 UBSan。macOS 使用未改动的 ESPProvision 3.2.0 Security 2 源码对测自研协议和密码学，覆盖双向 SRP 证明、错误证明、AES-GCM 标签校验、计数器进位、关联失败和 DHCP 超时后的加密重置及模拟 IPv4 查询。运行 `bash kernel/provision/host-test/run.sh`，SDK 源码准备方式见 [客户端构建](../../tools/ios-provision/README.md#准备和构建)。结果位于 `build/provision-host-test/run.log`。
- 固定 SDK 的 SoftAP 传输通过 Apple URLSession 本机回环夹具。覆盖分段 POST、二进制响应、跨连接 Cookie 和 Cookie 丢失后重建会话。结果位于 `build/provision-http-check/run.log`。
- 现有自研 C3 Station、SoftAP 和 NimBLE GATT Server 与 `62158fa` 基线逐字节一致。对应 SHA-256 为 `4da41b7969a1e082510b42cecb65d68683a4e633f8d7d36ac7f07cc4a5b700e5`、`5492661fd28945cc6c8e8dbe4a358feaaa88936f2f0f6f4ad4731f22942efbf6` 和 `74b1b5c6e8f0988c371fdd6f7baddbd54c8e5cd0f4255474e536bb4a647549e3`。C3 BLE 启动探针通过 QEMU，日志位于 `build/wifi-provision-regression/ble-post.log`。

官方 SoftAP 和 BLE 已用同一部 iPhone 完成错误密码重试及独立复位。自研首轮 SoftAP 实测发现 DHCP Server 与 STA 租约冲突探测同时占用定时器，耗尽原来的 lwIP 定时器池。修订版为这两个定时器分别预留槽位，增加 16 B 静态 RAM。 [当轮实板记录](../../docs/data/c3-wifi-provision-verification.txt)

## 同板验收

1. 确认目标板的串口未被其他程序占用。在相同 UART0 115200 8N1 接线下先核对原应用，确认芯片 ID 5、ROM 版本和 4 MiB Flash。两份官方镜像和自研镜像合计覆盖的最高擦除地址为 `0x10c000`。烧录前先对 `[0x0, 0x10c000)` 双读备份并逐字节比较，保留 SHA-256 和原应用串口输出。用官方目录各自的 `flash_args` 或自研合并镜像的写入范围烧录。
2. 用同一台 iPhone、同一份固定客户端、同一独立可见 2.4 GHz WPA2-PSK／CCMP DHCP 热点跑四组。目标热点的网段避开 `192.168.4.0/24`。可优先用信道 6 以匹配自研 SoftAP 的初始信道。Mac 保持原网络，只操作板端串口和保存结果。
3. 官方候选按各自镜像启动，设备名以 UART `PROV READY service=…` 为准。自研候选等待 `PROV SELECT`，发送 `a` 等待 `PROV AP_READY`，或发送 `b` 等待 `PROV BLE_READY`。自研设备名为 `PROV_GAGENTS`。iPhone 的 SoftAP 测试需要加入板端热点并允许本地网络，BLE 测试需要允许蓝牙。
4. 每组先提交一份格式有效的错误密码，等待客户端报告失败和板端进入重试，接着在同一入口提交正确密码，记录客户端确认的 IPv4 和板端匹配的关联、DHCP 行。独立复位后，再用正确密码复测。自研记录 `PROV ASSOCIATED`、`PROV DHCP_READY` 和失败时的 `PROV FAILED`，官方记录 `PROV STA_ASSOCIATED`、`PROV DHCP_BOUND` 和 `PROV STATUS_CONNECTED`。客户端证据保留版本、入口与结果，排除目标凭据及测试口令。
5. 结束后从 `0x0` 写回原始备份，回读完整覆盖区并逐字节比较，再复位核对原应用输出并归还串口。 [接线](../../README.md) · [macOS 串口复测](../../comparators/esp-idf/serial/README.md#macos-串口备用路径)
