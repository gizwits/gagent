# ESP-IDF 对照构建

默认构建面向 ESP32-C3-DevKitC-02U，使用 UART0（GPIO21 TX、GPIO20 RX，115200 8N1）。ESP8684-DevKitC-02 支持 Hello 和双周期对照，使用 UART0（GPIO20 TX、GPIO19 RX，74880 8N1）。各负载沿用[共同契约](../../docs/phase-1.md)。

| 负载 | 构建参数 | 应用行为 |
| --- | --- | --- |
| Hello World | `hello` | 就绪即打印 `hello world`，之后每 1000 ms 打印一次。 |
| I²C 主机 | `i2c [地址 [寄存器]]` | I²C0，SDA GPIO4、SCL GPIO5，100 kHz。默认探测 `0x48`。指定寄存器时，地址 ACK 后用重复 START 读一字节。每轮完成后延时 1000 ms。 |
| 双周期任务 | `periodic` | 就绪打印 `ready`，两任务从同一个 FreeRTOS tick 起算，分别每 250 ms 和 1000 ms 打印 `tick A` 和 `tick B`。首个节拍在各自的首个周期后释放。 |
| UART CLI | `cli` | C3 和 4 MiB C2 的应用任务使用 UART0 驱动并提供四条命令。用 `cli-diag` 构建堆诊断镜像。 [协议与复测](../../docs/uart-cli.md) |
| NimBLE GATT Server | `ble` | C3 和 4 MiB C2 广播服务 `180D`，连接后可读特征 `2A37` 的固定字节 `00 48`。用 `ble-diag` 构建堆诊断镜像。 |
| Wi-Fi Station | `wifi` | C3 和 4 MiB C2 扫描并关联指定 WPA2-PSK／CCMP AP，获取 DHCPv4，再按串口输入执行 DNS 查询或同网段 UDP 回显。 |
| Wi-Fi SoftAP | `wifi-ap` | C3 和 4 MiB C2 广播 WPA2-PSK／CCMP 热点，为一台客户端分配 DHCPv4 地址并提供 UDP nonce 回显。 |
| Wi-Fi 配网 | `wifi-prov-softap` / `wifi-prov-ble` | C3 分别通过 SoftAP 或 NimBLE 接收 Security 2 会话中的目标 Wi-Fi 凭据，在客户端查询 DHCPv4 结果后自动收起配网服务。 |

## 固定镜像与复测构建

在 `comparators/esp-idf/` 运行以下命令。构建用 Docker。首次拉取需要联网，构建容器本身禁用网络。

```sh
./idf.sh pull
./idf.sh versions
./idf.sh build hello
./idf.sh build i2c
./idf.sh build periodic
# 例如 BME280，地址 0x76，读芯片 ID 寄存器 0xd0
./idf.sh build i2c 0x76 0xd0

./idf.sh build --target esp32c2 hello
./idf.sh build --target esp32c2 periodic
```

官方 `docker.io/espressif/idf:v6.0.1` 的 OCI index 摘要见下表。可以用 `docker buildx imagetools inspect docker.io/espressif/idf:v6.0.1` 复核标签与平台清单。入口通过完整平台摘要运行 `linux/arm64` 镜像。 [Espressif 镜像](https://hub.docker.com/r/espressif/idf/tags?name=v6.0.1)

| 对象 | SHA-256 摘要 |
| --- | --- |
| OCI index | `sha256:efc19fae2f52fc6873630c668da26aa834139a063b5fb73a46ebc0dbd217b587` |
| `linux/arm64` manifest | `sha256:622e2c779f855334d1ec093eafc3b767e4a70fec2b7bfaa63863a80a782af7b7` |

`sdkconfig.defaults` 固定了 `-Os`、1000 Hz FreeRTOS tick、INFO 应用与 bootloader 日志、DIO、4 MiB Flash 及单个 factory 应用分区。C3 配置用 160 MHz CPU 和 40 MHz Flash。C2 配置用 26 MHz 晶振、120 MHz CPU 和 30 MHz Flash。项目启用 `MINIMAL_BUILD` 和 IDF 的可复现构建设置。双周期任务的两块静态栈各为 2048 B，栈和静态 TCB 已计入链接静态 RAM。

I²C 使用 v6.0.1 随附的旧版官方驱动，探测和寄存器读均能根据驱动返回值区分 NACK 与超时。每次事务传入 10 个 tick（10 ms）的软件等待参数，保留驱动默认的硬件超时和复位恢复。 [v6.0.1 I²C 驱动源码](https://github.com/espressif/esp-idf/blob/v6.0.1/components/driver/i2c/i2c.c)

C3 构建目录为 `build/hello`、`build/i2c`、`build/periodic`。自定义 I²C 参数的目录名带规范化后的十六进制参数，例如 `build/i2c-0x76-0xd0`。地址范围为 `0x08` 至 `0x77`，寄存器范围为 `0x00` 至 `0xff`。C2 构建目录为 `build/esp32c2/hello` 和 `build/esp32c2/periodic`。每次构建从提交的配置和所选参数重新生成目录内的 `sdkconfig`。

### NimBLE 同口径镜像

```sh
./idf.sh build ble
./idf.sh build ble-diag
./idf.sh build --target esp32c2 ble
./idf.sh build --target esp32c2 ble-diag
```

沿用同板自研镜像的公开地址、名称、30–60 ms 广播参数和默认发射功率。C3 使用 80 MHz CPU、40 MHz DIO Flash、+9 dBm，C2 使用 120 MHz CPU、30 MHz DIO Flash、0 dBm。保留一个连接，ATT MTU 为 23，Host 栈为 6144 B。每次重启进行全量 PHY 校准，禁用校准持久化和软件共存。Bootloader 和应用的 ESP-IDF 日志级别为 WARN。 [自研 GATT Server](../../kernel/ble/README.md)

`ble` 用于镜像大小和复位到首个可发现广播测量。`ble-diag` 在首次广播启动约 1 秒后、无连接时输出 `BLE_RAM` 的主 SRAM 空闲堆和最大空闲块，启用堆诊断前已排除 RTC FAST RAM。`BLE_RAM_PROBE` 记录调度探针前后的空闲堆差值。运行时使用量包含 ESP-IDF 的任务、Controller、Host 和诊断探针。C3 产物放在 `build/ble`、`build/ble-diag`，C2 放在 `build/esp32c2/` 下的同名目录。

### Wi-Fi Station

```sh
./idf.sh build wifi
./idf.sh build wifi-diag
python3 scripts/report.py build/wifi
python3 scripts/report.py build/wifi-diag
./idf.sh build --target esp32c2 wifi
./idf.sh build --target esp32c2 wifi-diag
python3 scripts/report.py build/esp32c2/wifi
python3 scripts/report.py build/esp32c2/wifi-diag
```

C3 使用 80 MHz CPU 和 40 MHz DIO Flash。C2 使用 26 MHz 晶振、120 MHz CPU、30 MHz DIO Flash 和 ECO4 最低版本，下载用 115200，应用串口用 74880。两板使用 4 MiB Flash 和单 factory 分区。Station 在扫描前关闭省电并打印 `WIFI DRIVER_READY`。凭据经 UART0 输入并存入 RAM，PHY 每次启动重新校准。烧录照 `flash_args` 保持 bootloader、分区表和应用的独立位置。

UART 提示 `WIFI INPUT mac_ipv4` 接受 `dns` 或 Mac IPv4。`dns` 只使用 DHCP option 6 的首个 IPv4 解析器，经 UDP/53 查询一次 `example.com` A，收到匹配的有效响应才打印 `WIFI DNS_OK`。Mac IPv4 保留同网段 UDP nonce 回显。

两版共用自研说明中的私有凭据管道与 `c3tool wifi-timing`。C2 对照采用相同的首次连接有限重连策略。正式镜像采集 10 次 EN 复位时序，`wifi-diag` 使用 `--ram --samples 3`，采集 `WIFI DNS_OK` 后约 1 秒仍关联时的内部堆。 [C3 操作命令](../../kernel/README.md#构建与复测) · [C2 操作命令](../../kernel/README.md#c2-wi-fi-station)

### Wi-Fi SoftAP

```sh
./idf.sh build wifi-ap
python3 scripts/report.py build/wifi-ap
./idf.sh build --target esp32c2 wifi-ap
python3 scripts/report.py build/esp32c2/wifi-ap
```

该入口基于 v6.0.1 的 `examples/wifi/getting_started/softAP`。两板使用同一固定容器和 4 MiB DIO Flash。C3 使用 80 MHz CPU 和 40 MHz Flash，广播 `GAgents-C3-AP`。C2 使用 ECO4（ROM v2.0）或更新版本、26 MHz 晶振、120 MHz CPU 和 30 MHz Flash，广播 `GAgents-C2-AP`。C2 下载用 115200，应用串口用 74880。ESP-IDF 依次加载通用、板卡、负载、负载的目标配置，C3 的 80 MHz 选项放在负载的 C3 配置中。 [v6.0.1 SoftAP 示例](https://github.com/espressif/esp-idf/tree/v6.0.1/examples/wifi/getting_started/softAP)

两板均仅启用 AP 模式，在 2.4 GHz 的信道 6 广播，带宽 20 MHz，最多一台客户端，采用 WPA2-PSK／CCMP，PMF 可用且非强制。板端为 `192.168.4.1/24`，使用 ESP-IDF 的 DHCPv4 Server，UDP `45550` 回显完整的 16 字节请求。PHY 每次启动进行全量校准。

各段位置和 Flash 参数取自相应构建目录的 `flash_args`。确认串口未被占用，核对目标板并确认两次读取的 Flash 备份一致后再烧录。Mac 用 `c3tool wifi-ap-serial PORT` 采集 UART。C2 的命令为 `c3tool --chip esp32c2 --console-baud 74880 wifi-ap-serial PORT`。采集在 `WIFI AP_INPUT password` 后从本机无回显输入发送 8–63 字节的可打印 ASCII 口令，凭据使用 Wi-Fi RAM 存储。 [凭据输入与 C3 实板记录](../../kernel/README.md#c3-wi-fi-softap)

C2 在 `WIFI AP_READY` 之前核对 `WIFI_IF_AP` 与已启动的 netif 地址，记录 `WIFI AP_BSSID` 供客户端比对。固定版 Authenticator 从 `WIFI_IF_AP` 获取自己的地址。C2 的 Mac 保持原网络并采集 UART，同一部 iPhone 在官方和自研两轮各一次冷启动后扫描、关联并自动取得新租约。验收核对板端 `WIFI AP_READY`、`WIFI AP_CLIENT_CONNECTED`、`WIFI AP_LEASE` 和 `WIFI AP_UDP_OK`，以及可取得的 iPhone IPv4、UDP 源端口和完整 nonce。C3 也可按内核说明用 `c3tool wifi-ap-client WIFI_INTERFACE` 验证 Mac 客户端。 [固定版 Authenticator](https://github.com/espressif/esp-idf/blob/v6.0.1/components/wpa_supplicant/esp_supplicant/src/esp_hostap.c) · [C2 两轮记录](../../docs/data/c2-wifi-softap-verification.txt)

### C3 Wi-Fi 配网

```sh
./idf.sh pull
./idf.sh provisioning fetch

./idf.sh provisioning prepare
./idf.sh build wifi-prov-softap
./idf.sh build wifi-prov-ble
shasum -a 256 -c provisioning/images.sha256
python3 scripts/report.py build/wifi-prov-softap
python3 scripts/report.py build/wifi-prov-ble
```

`fetch` 从乐鑫注册表下载并验证三个公开归档，存在于 `build/provisioning/sources/`。可把同一组归档复制到另一台宿主机后直接执行 `prepare`。`prepare` 重新核对 SHA-256，在 `build/provisioning/project/` 展开上游工程并应用本仓库补丁。两次容器构建使用固定的 v6.0.1 arm64 摘要和 `--pull never`、`--network none`，组件管理器关闭，CMake 直接引用准备好的本地组件。官方镜像中的 ESP-IDF 提交为 `8c19b156084a0753687347cca1f5355782893533`。

| 归档 | 固定版本 | SHA-256 |
| --- | --- | --- |
| 注册表官方 `wifi_prov` 示例 | 1.4.0 配套 | `dff3c645fe02b8f5082c04bf9de189c59460d6864c3d88987e0950e439de25ab` |
| `espressif/network_provisioning` | 1.4.0 | `580b92bb6d5769502d74da30cb2ca7548a487e2871a2eae431c12ff10e2ba726` |
| `espressif/json_generator` | 2.1.0 | `19a0e9b9dab19474585bb3456f90efe358ef1c739b04f282d3f577255ba80b71` |

配网组件声明 ESP-IDF `>=5.1` 和 `json_generator ^2.0.0`。注册表记录的源码提交分别为 `c492b27913079a61f05fa738903f33709f925e6c` 和 `0e17e634b2236848fcbbd30bba0f8d4d357e5195`。`json_generator` 无额外 Registry 依赖。补丁删除示例的串口二维码和 URL，因此无需取用示例声明的 `qrcode` 组件。 [官方示例](https://components.espressif.com/components/espressif/network_provisioning/versions/1.4.0/examples/wifi_prov) · [组件依赖](https://components.espressif.com/components/espressif/network_provisioning/versions/1.4.0/dependencies) · [JSON Generator](https://components.espressif.com/components/espressif/json_generator/versions/2.1.0)

两版使用 80 MHz CPU、4 MiB DIO Flash、40 MHz Flash 时钟、UART0 115200，以及官方示例公开的 Security 2 测试用户 `wifiprov`、测试口令 `abcd1234` 和原始 salt/verifier。Security 2 使用 `sec_patch_ver=1` 的 AES-GCM 计数器。测试口令用于配网会话，与目标 WPA2 热点密码分别输入。板端发现名为 UART `PROV READY service=…` 中的 `PROV_…`。SoftAP 是开放热点，HTTP 地址为 `192.168.4.1`，使用 APSTA 保留入口。BLE 使用 UUID `021a9004-0382-4aea-bff4-6b3f1c5adfb4` 和软件共存，连接期间仍可关联 Wi-Fi 和取得 DHCP 租约。

目标凭据经 Security 2 会话进入 Wi-Fi RAM 配置，关闭 Wi-Fi NVS、PHY 校准持久化和 BLE 绑定存储。补丁清零组件的解包、临时和待提交凭据，取消包含目标凭据的应用事件与日志，关闭驱动日志。串口核对 `PROV STA_ASSOCIATED`、`PROV DHCP_BOUND ipv4=…` 和客户端查询时的 `PROV STATUS_CONNECTED`。正常重置回到配网。同一入口保留一次关联失败或 15 秒 DHCP 超时的状态，客户端可重新提交。对照继续使用固定 ESP-IDF Protocomm 与无线库的内部 RAM 缓冲区。

使用同一台 iPhone、同一客户端和独立的 2.4 GHz WPA2、DHCPv4 目标热点分别验证两路。目标网段避开 SoftAP 的 `192.168.4.0/24`。SoftAP 测试时 iPhone 加入板端热点并允许客户端访问本地网络。BLE 测试时允许客户端访问蓝牙。Mac 保持原网络，只经 UART 记录脱敏事件。独占串口后，按产物的 `flash_args` 核对写入区并双读备份。测试结束后恢复原数据，逐字节回读并确认原应用正常启动。

2026-12-07 在独立目录干净复建，两份应用、bootloader、分区表和 `sdkconfig` 均逐字节一致。原有 C3 `wifi`、`wifi-ap`、`ble` 对照通过构建。实板结果与运行时 RAM 待采集。

| 入口 | 应用镜像 | 链接静态主 SRAM | 应用擦除范围（不含尾地址） |
| --- | ---: | ---: | --- |
| SoftAP | 843168 B | 92272 B | `[0x010000, 0x0de000)` |
| BLE | 1029120 B | 115469 B | `[0x010000, 0x10c000)` |

共用的 bootloader 擦除范围为 `[0x000000, 0x006000)`，分区表为 `[0x008000, 0x009000)`。三段分别写入 `0x0`、`0x8000` 和 `0x10000`。

## 复算镜像与链接静态 RAM

```sh
python3 scripts/report.py build/hello
python3 scripts/report.py build/i2c
python3 scripts/report.py build/periodic
python3 scripts/report.py build/i2c-0x76-0xd0
python3 scripts/report.py build/esp32c2/hello
python3 scripts/report.py build/esp32c2/periodic
```

报告使用 `flasher_args.json`、烧录文件、应用 ELF、`esp_idf_size` 的 `size.json` 及从已生成的分区表解出的 `partitions.csv`。扇区数按写入范围覆盖的 4 KiB 扇区取并集。链接统计包含驻留在主 SRAM 的代码和数据，也包含编译时分配的静态任务栈。运行时堆的已用／剩余、动态分配的系统栈和运行期间的保留区需在应用启动后单独测量。 [测量与验证记录](measurements.md)

### 堆和调度诊断

在仓库根目录导出已提交的对照源码，在临时目录应用探针并使用同一固定镜像构建。

```sh
diag_dir=$(mktemp -d)
git archive HEAD comparators/esp-idf | tar -x -C "$diag_dir"
git -C "$diag_dir" apply comparators/esp-idf/diagnostic-probes.patch
(cd "$diag_dir/comparators/esp-idf" && ./idf.sh build hello && ./idf.sh build periodic)
```

复测 C2 诊断版时，两条 `./idf.sh build` 命令均加 `--target esp32c2`。

烧录诊断镜像后采集 UART0 至少 17 秒。`DIAG_HEAP` 记录主 SRAM 堆并扣除 RTC 堆。`DIAG_SCHED` 以第 3 至第 13 条 Hello 或 `tick B` 间的 ESP Timer 为时钟，报告 FreeRTOS 非 Idle 时间。 [两板 Hello 实板诊断](../../docs/benchmarks/hello.md#esp-idf-实板诊断) · [两板双周期实板诊断](../../docs/benchmarks/periodic.md#esp-idf-实板诊断)

## 实板验收

确认串口未被占用后，可用 OrbStack 转发 UART0，或使用宿主机同版本工具烧录及监视。I²C 复测用相同 3.3 V 从机、地址、寄存器和外部上拉。需要实板测量 ACK、寄存器读值、空载 NACK、卡住后的超时与恢复及 SCL／重复 START 波形。时序复测使用相同串口及采样方式，记录复位到就绪标记与稳态间隔。Hello 烧录后可从仓库根目录用 `make timing PORT=/dev/cu.…` 复测。I²C 就绪时间取首条地址结果的行结束。 [串口复测命令](serial/README.md)
