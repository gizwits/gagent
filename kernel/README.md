# ESP32-C3 与 ESP32-C2 最小内核

默认板卡为 ESP32-C3-DevKitC-02U。ESP8684-DevKitC-02 支持 Hello 和双周期。ROM 从 Flash `0x0` 将单个段加载到 IRAM。启动代码关闭中断，建立独立调度栈，清零 `.bss`，初始化平台后调用样例的 `app_init()`。构建直接链接 freestanding C 与 RISC-V 汇编，使用仓库的 Rust `c3tool` 封装和烧录。内核与裸机共用 SoC 内存图，C3 的 I²C 样例共用 I²C0 驱动。 [首轮共同契约](../docs/phase-1.md) · [板卡与芯片配置](../docs/targets.md)

内核为两个任务静态预留控制块，每个样例提供独立的任务栈。普通 ABI 调用保存和恢复 `sp`、`ra` 与 `s0`–`s11`。任务睡眠时交回控制权，调度器轮转选择可运行任务，任务返回后退出调度。空闲时轮询 52 位 SYSTIMER，C3 的计数速率为 16 MHz，C2 为 10.4 MHz。到期判断考虑计数器回绕。双周期任务使用共享起点和绝对截止时间。I²C 每轮结束后相对睡眠 1000 ms。内核使用静态内存，无堆或运行时内存池。

## 构建和复测

首轮裸机和内核复测统一使用 **Clang/LLD 13.0.1**。目标为 `riscv32-none-elf`，使用 `MARCH=rv32imc`。两份 Makefile 都设置 ABI `-mabi=ilp32` 和 C 优化 `-Os`。Espressif Clang/LLD 20.1.1（`rv32imc_zicsr`）的测量保留为历史对照。

从仓库根目录运行。将 `LLVM_BIN` 换成 Clang 和 LLD 13.0.1 的 `bin` 目录。`make` 通过 Rust 和 Cargo 构建主机端 `c3tool`。切换工具链或 `MARCH` 后若复用原构建目录，每个配置首次重建时给相应的 `make` 加 `-B`。下面的 QEMU 命令会强制重建四个内核配置。各配置的 ELF、链接 map 和 ROM 镜像位于 `build/<板卡>/kernel/<样例>/`。也可用 `BUILD` 指定构建根目录。相对路径以 `kernel/` 为起点。

```sh
LLVM_BIN=/path/to/llvm-13.0.1/bin
export CLANG="$LLVM_BIN/clang" RISCV_LD="$LLVM_BIN/ld.lld" MARCH=rv32imc
"$CLANG" --version
"$RISCV_LD" --version

make -C kernel
make -C kernel SAMPLE=hello
make -C kernel SAMPLE=i2c I2C_ADDR=0x76
make -C kernel SAMPLE=i2c I2C_ADDR=0x76 I2C_REG=0xd0
make -B -C kernel test-qemu QEMU=/path/to/espressif/qemu-system-riscv32
```

沿用同一环境，运行 `make PERIODIC=1 BUILD=build/phase1-llvm13-bare` 构建裸机双周期对照。

C3 的 `test-qemu` 需要 Python 3.8+ 和支持 `-M esp32c3` 的 Espressif QEMU。它为四份镜像分别创建临时 Flash，从 ROM 启动并检查 UART 应用行。可重定向输出以保存 ROM 日志、串口原始行和主机到达时间。

确认串口未被占用后，可用 `make -C kernel run PORT=/dev/cu.…` 烧录并观察默认双周期样例。加入上述 `SAMPLE` 和 I²C 参数可切换样例，`MANUAL=1` 可用按键进入下载模式。当前镜像会覆盖 Flash 的首个 4 KiB 擦除扇区。Hello 烧录后可从根目录运行 `make timing PORT=/dev/cu.…`，复用裸机的主机侧计时口径。 [接线与串口说明](../README.md)

## C2 构建与复测

首次写入前按开发板说明确认串口、ROM 芯片 ID 和 Flash 容量。以下命令以 4 MiB 模组为例。`SAMPLE=hello` 或 `SAMPLE=ticks` 的产物各自位于 `build/esp8684-devkitc-02/kernel/<sample>/{2,4}mib/`。仅构建默认选择 2 MiB。 [C2 接线与探测](../README.md#esp8684-devkitc-02)

```sh
make -C kernel BOARD=esp8684-devkitc-02 SAMPLE=hello
make -C kernel BOARD=esp8684-devkitc-02 SAMPLE=ticks FLASH_SIZE_MIB=4
make -C kernel run BOARD=esp8684-devkitc-02 SAMPLE=ticks FLASH_SIZE_MIB=4 PORT=/dev/cu.usbserial-110
make timing BOARD=esp8684-devkitc-02 PERIODIC=1 PORT=/dev/cu.usbserial-110
```

测内核 Hello 时，烧录时选 `SAMPLE=hello`，计时命令省略 `PERIODIC=1`。 [C2 Hello 实板记录](../docs/benchmarks/hello.md#4-mib-c2) · [C2 双周期实板记录](../docs/benchmarks/periodic.md#4-mib-c2)

## 验证与资源记录

双周期烧录后，从仓库根目录运行 `make timing PERIODIC=1`。Hello 烧录后运行 `make timing`。两种命令都可以用 `PORT=...` 显式选口。版本、镜像尺寸、SRAM 分配、原始时序样本及待验收事项见 [Hello World 实测](../docs/benchmarks/hello.md) · [双周期实测](../docs/benchmarks/periodic.md)。

实板首版因执行 `csrw mie, zero` 在入口处触发非法指令。C3 启动改为清除 `mstatus.MIE`，实板复测通过。QEMU 测试可检查样例输出顺序，这条兼容性差异由实板测试发现。 [C3 全局中断控制](https://documentation.espressif.com/esp32-c3_technical_reference_manual_en.pdf#page=35)

## C3 Wi-Fi Station

目标为 4 MiB ESP32-C3-DevKitC-02U，要求 ROM ECO3 或更新。Wi-Fi 独立镜像复用已有 C3 启动、Flash MMU 与中断入口。CPU 和 APB 固定为 80 MHz，射频在 Station 运行期间常开。Wi-Fi 驱动、定时器和应用运行在固定栈的优先级协作任务上。应用任务独占 `NO_SYS=1` 的 lwIP，接收队列暂存驱动缓冲，完成拷贝后归还。TX 使用驱动的拷贝接口。

### 构建与复测

从仓库根目录运行。将工具路径换成 Espressif GCC `esp-15.2.0_20251204` 和 esptool `v5.3.dev3` 的安装位置。

```sh
make -C kernel/wifi \
  CROSS=/path/to/riscv32-esp-elf/bin/riscv32-esp-elf- \
  ESPTOOL=/path/to/esptool IDF_SOURCE=/path/to/esp-idf-v6.0.1
cargo build --manifest-path tools/Cargo.toml --bins
```

产物为 `build/esp32-c3-devkitc-02u/kernel/wifi/station.{bin,elf,map}`。烧录前先确认 C3 ROM ID 5、4 MiB Flash 和原应用。镜像从 `0x0` 写入，按所有待测镜像的最高 4 KiB 擦除上界双读备份。试验后写回原始备份，再逐字节回读并检查原应用串口。 [实板接线](../README.md)

接好外置 2.4 GHz 天线，使用信道 1–11、可见 SSID、WPA2-PSK／CCMP 和启用 DHCP 的测试 AP。用 115200 8N1 打开串口，复位后按提示各输入一行 SSID、验收目标和 8–63 字符的 WPA2 密码。终端输入禁用回显，凭据只在 RAM 中使用。保留串口提示 `WIFI INPUT mac_ipv4`，该行接受两种输入。

| 输入 | 验收方式 |
| --- | --- |
| Mac IPv4 | Mac 与 C3 在同一个 IPv4 子网。Mac 运行 `tools/target/debug/wifi-echo MAC_IPV4` 监听 UDP 45550。板端核对回包长度与完整内容后输出 `WIFI UDP_OK`，Mac 侧 `WIFI ECHO_SENT` 记录同轮 nonce。 |
| `dns` | C3 使用 DHCP option 6 的首个 IPv4 DNS 服务器，经 UDP 53 发出一次 `example.com` A 查询，收到匹配的有效 A 答复后输出 `WIFI DNS_OK`，并记录解析器和返回地址。Mac 通过 UART 输入并收集日志。 |

```sh
(
  saved_tty=$(stty -g)
  trap 'stty "$saved_tty"' EXIT
  stty -echo
  tools/target/debug/c3tool console /dev/cu.usbserial-110
)
```

串口依次记录 `WIFI SCAN_FOUND`、`WIFI ASSOCIATED`、`WIFI IP_READY` 和所选模式的成功行。复位后重复一轮。失败记录包含 `WIFI FAIL stage=…`。DNS 阶段区分 DHCP 未提供解析器、查询未发起、无有效答复和超时。

首次关联阶段收到驱动的 2（认证失效）、201（连接扫描未找到目标）或 204（四次握手超时）时，按 200、400、800 ms 退避，最多向原选定 BSSID 重连三次。已在恢复过程中收到通用连接失败 205 时，可继续使用剩余重试次数。全部尝试共用 20 秒预算。`WIFI RETRY` 记录原因、下一次尝试编号和退避时间。进入 DHCP 前结束首次关联重试。

DHCP 收到 ACK 后沿用固定版 ESP-IDF lwIP 的快速 ARP 冲突检查，两次等待各 500 ms。收到占用该地址的 ARP 应答时发送 `DHCPDECLINE` 并重新申请，通过检查后才输出 `WIFI IP_READY`。

正式镜像的 DNS 复位时序用以下命令采集。凭据由本机终端经私有管道送入工具。工具在每次 EN 复位后自动输入，CSV 记录密码写入结束和驱动就绪、扫描确认、关联、IPv4 可用、DNS 成功各行的首字节到达时间。

```sh
(
  saved_tty=$(stty -g) || exit 1
  trap 'stty "$saved_tty"' EXIT
  trap 'exit 1' INT TERM HUP
  stty -echo || exit 1
  printf '测试热点 SSID：' >&2
  IFS= read -r hotspot_ssid || exit 1
  printf '\nWPA2 密码：' >&2
  IFS= read -r hotspot_password || exit 1
  printf '\n' >&2
  printf '%s\n' "$hotspot_ssid" "$hotspot_password"
) | tools/target/debug/c3tool wifi-timing --samples 10 /dev/cu.usbserial-110
```

用相同的构建参数加 `WIFI_DIAG=1` 生成 `wifi/diag/station.bin`。烧录诊断镜像后将末行参数替换为 `wifi-timing --ram --samples 3 /dev/cu.usbserial-110`，采集 DNS 成功后约 1 秒仍关联时的内部堆。 [Wi-Fi Station 官方对照](../comparators/esp-idf/README.md#wi-fi-station)

默认构建在 WPA2 的 PBKDF2 中使用 C3 SHA-1 外设。用相同的构建参数加 `WIFI_WPA_PROFILE=software` 或 `WIFI_WPA_PROFILE=hardware`，生成 `wifi/wpa-software/station.bin` 和 `wifi/wpa-hardware/station.bin`。烧录后将采集参数替换为 `wifi-timing --wpa --samples 10 /dev/cu.usbserial-110`。CSV 新增板端 PBKDF2 累计耗时、首个进入 WPA 状态机的 M1 到本地认证完成回调的耗时，以及 PBKDF2 调用数和硬件成功调用数。板端在 DNS 结果之后才输出这些计时，整程仍以主机读到 `WIFI DNS_OK` 为终点。

### 链接边界

- Wi-Fi 归档为 `libcore.a`、`libnet80211.a`、`libpp.a`，修订 `cd66d383a2634e2c7a1998a7d82c5ea41074c5af`。PHY 为 `libphy.a`，修订 `ac744ff2c5c39c63f8cdd503d4074905647fdbb6`。链接使用 C3 ROM 符号、同版 PHY 初值和 GCC 运行时。map 中依赖 `coex_pti_print` 的 PHY 调试段被回收。
- WPA2-PSK／CCMP 及软件密码学取自 ESP-IDF `8c19b156084a0753687347cca1f5355782893533` 的 `wpa_supplicant`。lwIP 使用 `fd432e4ee2cfb7f7f1c7eb7227e0173412e7b84e` 的以太网、ARP、IPv4、DHCP、UDP 和 DNS，快速 ARP 检查取自同一 ESP-IDF 版本的 `components/lwip/port/acd_dhcp_check.c`。构建检查提交、跟踪文件状态和实际归档 SHA-256。 [源码检查](wifi/check_sources.py)
- PBKDF2 沿用固定版的 HMAC 与派生逻辑，仅将这条调用路径的 SHA-1 换成依据同版 SoC 寄存器定义的 PIO 后端。外设等待有上限，无法完成时由原软件路径重新派生。 [SHA 适配](wifi/sha.c)
- GAgent 实现 Wi-Fi OS ABI、事件投递、定时、队列和内存适配。ESP-IDF 框架和 FreeRTOS 用于官方对照。首版区域配置采用固定的 `01` 域与 20 MHz 信道带宽。

### 实板与离线记录

2026-12-05，C3 v0.4、4 MiB Flash，同板官方寄存器探针与自研候选均完成 PHY 和 MAC 启动。自研在 PHY 校准后开启 `0x60026014` 的位 6，使 MAC 就绪等待完成。将 20 MHz 配置移到 Station 启动前，扫描可收到结束事件。无插桩候选为 442424 B，SHA-256 `f74cd0893374ccc8ff2b8ebdba4f8b36a0845cb9ca94bfc4e5d68227305b3efb`，从 `0x0` 写入，擦除上界 `0x6d000`。

最终候选独立重建一致。Espressif QEMU 校验了 UART 输入失败路径和 OS 适配的 ISR 唤醒、超时、事件位、定时与递归锁。四个 C3 内核样例通过 QEMU，自研 C3 和 C2 GATT 镜像重建均与现有记录的 SHA-256 一致，C3 BLE 启动探针通过 QEMU。

原始记录在 `build/wifi-offline/board.K6e45GNR/`。`station-5-1.log` 是官方寄存器对照，`station-8-1.log` 有自研扫描结束事件，`station-9-1.log` 有无插桩候选的 `WIFI PHY_READY`、`WIFI DRIVER_READY` 及合成 SSID 的 `WIFI FAIL stage=scan cause=no_matching_ap`。Mac UDP 工具通过回环回包与输入过滤检查，该轮局域网日志记录了监听端口已就绪。该轮停在扫描失败路径。

首 `0xa7000` 字节已写回原始双读备份，并以 115200 波特率逐字节回读一致。原固件串口再次输出四行 `hello world`。回读摘要在 `restore.sha256`，原应用输出在 `restored-uart.log`。

后续窗口确认手机热点与 Mac 位于不同子网，结束了原回显复测并恢复原固件。首 `0xa7000` 回读一致，原串口再次输出四行 `hello world`。对应原始记录在 `build/wifi-offline/r.KMY6b34n/`。

加入 `dns` 后的候选独立重建一致，镜像为 442712 B，SHA-256 `1e418f415d9154e65cfdbd266f811e4a44d89b6513c90fe901292b4af641ab58`。C3 QEMU 中用模拟以太网对端验证了 DHCP option 6、一次 UDP/53 A 查询、跨子网解析器、缺解析器、空答复、错误源端口、无响应和原 IPv4 目标的 nonce 回显。结果在 `build/wifi-offline/dns-fixture/results.log`。

### 手机热点 DNS 验收

2026-12-05，C3 v0.4、4 MiB Flash。上述无插桩镜像在两轮独立复位后均记录 `WIFI SCAN_FOUND`、`WIFI ASSOCIATED`、`WIFI IP_READY` 和 `WIFI DNS_OK`。

| 轮次 | 热点信道与 RSSI | DHCPv4 地址 | DHCP DNS 解析器 | `example.com` A 答复 |
| --- | --- | --- | --- | --- |
| 1 | 6，−45 dBm | `172.20.10.4/28` | `172.20.10.1:53` | `172.66.147.243` |
| 2 | 6，−43 dBm | `172.20.10.4/28` | `172.20.10.1:53` | `172.66.147.243` |

原始记录在 `build/wifi-offline/d.fQ8txKUP/` 的 `station-4-1.log` 和 `station-4-2.log`。首次试次 `station-2-1.log` 记录握手超时 `reason=204`，原因尚未确定。独立诊断镜像的两轮记录 `station-3-1.log` 和 `station-3-2.log`，包括四次 EAPOL 报文、CCMP 密钥安装及随后 DHCP 和 DNS 成功。Mac UDP nonce 回显的实板验收仍待同子网环境。

验收结束后写回原固件，首 `0xa7000` 字节回读与备份逐字节一致，SHA-256 为 `83234360113a181fcfb3317044ff3d89d06e67c4e88d6a5e8b31013d29cbc8f4`。原应用输出四行 `hello world`，串口已交还。回读摘要和原应用输出在同目录的 `restore.sha256` 和 `restored-uart.log`。

## C3 Wi-Fi SoftAP

4 MiB ESP32-C3-DevKitC-02U 使用外置 2.4 GHz 天线。两版均运行可见的 `GAgents-C3-AP`，采用 AP-only、WPA2-PSK／CCMP、PMF 可用但非强制、信道 6、20 MHz 和一个客户端。板端为 `192.168.4.1/24`，分配 DHCPv4 租约，并在 UDP 45550 回显 16 字节请求。 [ESP-IDF 对照](../comparators/esp-idf/README.md#wi-fi-softap)

```sh
make -C kernel/wifi softap \
  CROSS=/path/to/riscv32-esp-elf/bin/riscv32-esp-elf- \
  ESPTOOL=/path/to/esptool IDF_SOURCE=/path/to/esp-idf-v6.0.1
cargo build --manifest-path tools/Cargo.toml --bins
```

产物是 `build/esp32-c3-devkitc-02u/kernel/wifi/softap/softap.{bin,elf,map}`。合并镜像从 `0x0` 写入，使用和 C3 Station 相同的固定工具链、四份厂商归档和 ROM 符号。固定版 WPA 子集增加 AP Authenticator，驱动通过 AP 回调传递 EAPOL 并安装 CCMP 密钥。应用在单任务内运行 `NO_SYS=1` lwIP、固定版 Espressif DHCP Server 和 UDP 回显，通过队列接收驱动帧。AP 的 lwIP 配置保留静态 ARP 条目，并在同一任务内处理每秒租约定时。 [链接边界](#链接边界)

独占串口后，先用 ROM 查询确认芯片 ID 5、4 MiB Flash 和原应用。双读并比较从 `0x0` 到本轮最高 4 KiB 擦除上界的原 Flash，核对镜像 SHA-256 后烧录。先测固定容器对照，完成恢复再测自研。每轮以独立冷启动采集，原 Flash 写回后逐字节回读，复位确认原应用并归还串口。

在 Mac 本机终端运行下列命令，从隐藏输入传送 8–63 个可打印 ASCII 字符作为临时 WPA2 密码。将 `PORT` 设为目标板的串口路径。采集会通过 DTR／RTS 复位到 Flash 启动。若由操作者上电并释放 EN，给 `wifi-ap-serial` 加 `--no-reset`，先打开采集再释放 EN。

```sh
set -o pipefail
(
  saved_tty=$(stty -g) || exit 1
  trap 'stty "$saved_tty"' EXIT
  trap 'exit 1' INT TERM HUP
  stty -echo || exit 1
  printf 'SoftAP 临时 WPA2 密码：' >&2
  IFS= read -r ap_password || exit 1
  printf '\n' >&2
  printf '%s\n' "$ap_password"
) | tools/target/debug/c3tool wifi-ap-serial "$PORT" | tee board.log
```

出现 `WIFI AP_READY` 后，用 Mac 的 Wi-Fi 菜单扫描并关联该热点，使用自动 DHCP。将 `WIFI_INTERFACE` 设为 Wi-Fi 的 BSD 接口名，例如 `en0`。每轮关联应产生板端新租约，Mac 端 DHCP ACK 的地址应与板端 `WIFI AP_LEASE` 一致。

```sh
set -o pipefail
tools/target/debug/c3tool wifi-ap-client "$WIFI_INTERFACE" | tee mac.log
```

客户端检查 DHCP ACK 的服务器、掩码及当前 IPv4，UDP socket 同时绑定该地址和 Wi-Fi 接口。一次验收需要板端依次记录 `WIFI AP_READY`、`WIFI AP_CLIENT_CONNECTED`、`WIFI AP_LEASE`、`WIFI AP_UDP_OK`，Mac 记录 `WIFI AP_DHCP_ACK` 和 `WIFI AP_UDP_REPLY`。板端 UDP 对端应等于 Mac 的本地地址和端口，两端的 16 字节 nonce 应完全相同。完成后让 Mac 恢复原 Wi-Fi 连接。 [镜像摘要与验证记录](../docs/data/c3-wifi-softap-verification.txt)

2026-12-06，经用户确认，两版实板均用同一部 iPhone 作为 Wi-Fi 客户端，Mac 保持原网络并采集 UART。两版各一次独立 USB 冷启动，均取得 `192.168.4.2/24` 新租约并完成 16 字节 UDP nonce 往返。Mac 客户端已完成离线检查，直连实板验收等 Mac 可在接入 SoftAP 时保持外网连接后再做。 [实板记录](../docs/data/c3-wifi-softap-verification.txt)

## C3 SoftAP／BLE Wi-Fi 配网

一份 ESP32-C3 固件通过 UART0 选择入口，两路由同一个固定 iPhone 客户端运行 Security 2 会话、提交 Wi-Fi 凭据并查询板端 DHCP IPv4。 [构建、依赖和同板验收](provision/README.md)

## C2 Wi-Fi Station

使用 4 MiB ESP8684-DevKitC-02，ROM 要求 v2.0（ECO4）或更新。晶振 26 MHz，CPU 120 MHz，APB 40 MHz，Flash 为 DIO 30 MHz。下载用 115200，应用与启动串口用 74880 8N1。复用 C2 BLE 已验证的 ROM 启动入口、64 KiB XIP 页和中断阵列。自研版使用 C2 专用 Wi-Fi／PHY 四份归档与 ECO4 ROM 符号，源码修订沿用 C3 的固定版本。 [C2 BLE 启动记录](ble/README.md#4-mib-c2-构建与实板记录) · [依赖核验](wifi/check_sources.py)

用上文相同的固定 GCC、esptool 和 ESP-IDF 源码构建。若已将工具位置加入 `PATH`，且源码位于默认的 `~/.espressif/v6.0.1/esp-idf`，可直接运行以下命令。

```sh
make -C kernel/wifi BOARD=esp8684-devkitc-02 FLASH_SIZE_MIB=4 station sha-kat
make -C kernel/wifi BOARD=esp8684-devkitc-02 FLASH_SIZE_MIB=4 WIFI_DIAG=1
```

正式、诊断和公开向量镜像分别为 `station.bin`、`diag/station.bin`、`sha_kat.bin`，位于 `build/esp8684-devkitc-02/kernel/wifi/4mib/`。三者均从 `0x0` 烧录。向量镜像通过时打印 `WIFI SHA_KAT pass sha1_cases=10 pbkdf2_cases=3`。C2 SHA-1 硬件路径使用同一个 PIO 后端和 C2 的 SHA 复位信号，保留固定软件回退。自研版固定堆为 104 KiB。

低功耗时钟复测用 `make -C kernel/wifi BOARD=esp8684-devkitc-02 FLASH_SIZE_MIB=4 WIFI_C2_LP_CLOCK=1 station`，镜像输出到 `4mib/lp-clock/station.bin`。此候选选择 RTC 内部 RC 慢钟，用 26 MHz 晶振实测 1024 个周期，将周期以 Q19 写入 RTC 并以 Q12 提供给 Wi-Fi。实板对照的变量是这组时钟设置。

烧录前确认 ROM ID 12，并核对 eFuse 与 JEDEC 均为 4 MiB。按所有自研和官方待写镜像的最高 4 KiB 擦除上界双读原 Flash，确认逐字节一致后再写入。结束后写回、逐字节回读，并复位确认原应用。

用上文的私有凭据管道，将末行改为 `tools/target/debug/c3tool --chip esp32c2 --console-baud 74880 wifi-timing --samples 10 PORT`。诊断镜像使用 `wifi-timing --ram --samples 3 PORT`。复测使用同一个 2.4 GHz WPA2-PSK／CCMP 热点和 DHCP option 6 首个 IPv4 DNS 解析器。正式与诊断版沿用有限重连、快速 ARP 和匹配的 UDP/53 A 答复检查。 [ESP-IDF 对照构建](../comparators/esp-idf/README.md#wi-fi-station)

C2 实板通过全部 13 个 SHA-1／PBKDF2 公开向量。默认 Wi-Fi 共存回调保留 ECO4 ROM 为事件 15 预置的 TX PTI。修正后同一手机热点上，自研正式镜像 10 次均完成 WPA2、DHCP 和 DNS，固定 ESP-IDF 对照为 8／10。原 Flash `[0,0x8c000)` 已恢复并逐字节回读。 [C2 实板基准和原始样本](../docs/benchmarks/wifi-c2.md)

## C2 Wi-Fi SoftAP

4 MiB ESP8684-DevKitC-02 使用 `GAgents-C2-AP`。AP-only，信道 6，20 MHz，WPA2-PSK／CCMP，PMF 非强制，最多一个客户端。板端为 `192.168.4.1/24`，提供 DHCPv4，在 UDP 45550 回显 16 字节。自研版复用 C2 Station 的启动、默认时钟、共存事件 15 和四份固定 C2 Wi-Fi／PHY 归档，以及 C3 SoftAP 使用的固定 AP Authenticator 与 DHCP Server 源码。输出 `WIFI AP_BSSID` 前核对 `WIFI_IF_AP`、Authenticator 和 netif 的 MAC。 [ESP-IDF 对照](../comparators/esp-idf/README.md#wi-fi-softap)

用 C2 Station 的固定 GCC、esptool 和 ESP-IDF 源码构建。产物位于 `build/esp8684-devkitc-02/kernel/wifi/4mib/softap/`，合并的 `softap.bin` 写入 `0x0`。

```sh
make -C kernel/wifi BOARD=esp8684-devkitc-02 FLASH_SIZE_MIB=4 softap
cargo build --locked --manifest-path tools/Cargo.toml --bins
```

先验收官方对照，功能通过后再烧录自研。每个窗口核对 ROM ID 12、eFuse 与 JEDEC 的 4 MiB 容量和原应用 `gagents_c2` 的 `ready`。按窗口内所有待写镜像计算最高 4 KiB 擦除上界，执行双读备份、写后验证、试验后的完整写回和逐字节回读。最后复位原应用并释放串口。下载波特率为 115200，UART0 采集为 74880 8N1。 [C2 无线移植检查](../docs/targets.md#c2-无线移植检查)

用同一部 iPhone 测两版。每轮断开 USB，再按住 EN 上电，用目标板的实际串口路径替换 `PORT`。沿用 C3 小节的本机隐藏输入管道，末行改用以下采集命令。采集打开串口后松开 EN。

```sh
tools/target/debug/c3tool --chip esp32c2 --console-baud 74880 \
  wifi-ap-serial --no-reset "$PORT" | tee board.log
```

iPhone 在每轮先忘记已有的 `GAgents-C2-AP`，待 `WIFI AP_READY` 后重新扫描、接入并确认自动分配的 IPv4、掩码和路由器。可用 iPhone「快捷指令」的「获取网络详细信息」查看当前连接的 Wi-Fi BSSID。将这次连接的观察记录为 `WIFI AP_IPHONE_JOIN ssid=GAgents-C2-AP addr=<IPv4> mask=<掩码> router=<路由器> bssid=<AP BSSID>`。用以下命令在 iPhone 的 a-Shell mini 发送一次 UDP 请求，将 `192.168.4.2` 换成手机刚取得的地址，再把输出行追加到 `iphone.log`。

```sh
python3 -c 'import os,socket; s=socket.socket(socket.AF_INET,socket.SOCK_DGRAM); s.settimeout(5); s.bind(("192.168.4.2",0)); p=("192.168.4.1",45550); s.connect(p); n=os.urandom(16); assert s.send(n)==16; r,q=s.recvfrom(17); assert (r,q)==(n,p); a,b=s.getsockname(); print(f"WIFI AP_IPHONE_UDP_REPLY local={a}:{b} peer={q[0]}:{q[1]} bytes={len(r)} nonce={r.hex()}")'
```

在 Mac 上比对同轮 ROM、AP 就绪、接入、新租约、AP BSSID 和完整 UDP 回包。Mac 保持原网络。含 BSSID 实值的 `board.log` 和 `iphone.log` 留在本机，公开台账保留测试地址、源端口、nonce 和 BSSID 比对结果。 [构建与实板记录](../docs/data/c2-wifi-softap-verification.txt)

```sh
tools/target/debug/c3tool --chip esp32c2 wifi-ap-verify board.log iphone.log
```

手机端日志字段齐全时，用上述命令核验。如果只取得手机回包片段，核对手机实际 IPv4、回包服务器、长度和完整 nonce，并在记录中注明缺失字段。

2026-12-06，同一部 iPhone 在固定 ESP-IDF 和自研版各自独立 USB 冷启动后，均完成 WPA2 接入、DHCPv4 和 16 字节 UDP 往返。官方轮重连后取得 `192.168.4.5`，手机回包片段与 UART 的长度和完整 nonce 一致，源端口由板端记录。自研轮取得 `192.168.4.2`，两端的源端口和完整 nonce 均一致。两版的板端 BSSID 相同，手机端 BSSID 未采集。 [两轮脱敏记录](../docs/data/c2-wifi-softap-verification.txt)

两轮后恢复整个 `[0,0x91000)`，回读与两份备份逐字节一致。原应用 `gagents_c2` 复位后输出 `ready`，串口已归还。
