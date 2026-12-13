# ESP-IDF 测量记录

## 固定镜像构建

2026-12-04，在 OrbStack 2.2.5 / Docker 29.8.2 上使用固定摘要的官方 `espressif/idf:v6.0.1` Linux ARM64 镜像构建。容器内架构为 `aarch64`，镜像配置 ID 为 `sha256:83811d1babcc0f60b7f4643892299eb1850cd7345c83c6c88c4e85677549dffe`，ESP-IDF 提交为 `8c19b156084a0753687347cca1f5355782893533`。 [固定平台摘要和构建命令](README.md#固定镜像与复测构建)

工具版本为 GCC 15.2.0（`esp-15.2.0_20251204`）、CMake 4.0.3、Ninja 1.11.1、Python 3.12.3、esptool 5.3.dev2、esp-idf-size 2.1.0、esp-idf-monitor 1.9.0。C3 构建使用公共、C3 和对应负载的 `sdkconfig` 默认值。寄存器读变体使用地址 `0x76` 和寄存器 `0xd0`。

四组正式构建的 16 个 ELF 和烧录文件逐一通过预检 SHA-256 校验。重建后可在此目录运行 `shasum -a 256 -c artifacts.sha256` 复核。 [产物 SHA-256](artifacts.sha256)

| 负载 | 应用 ELF（B） | 应用镜像（B） | 烧录文件合计（B） | 4 KiB 扇区数 | 主 SRAM 静态占用（B） |
| --- | ---: | ---: | ---: | ---: | ---: |
| Hello | 3,055,104 | 112,016 | 136,096 | 35 | 40,732 |
| I²C 探测 `0x48` | 3,298,452 | 124,480 | 148,560 | 38 | 45,448 |
| 双周期任务 | 3,058,764 | 112,768 | 136,848 | 35 | 45,060 |
| I²C 读寄存器 `0x76/0xd0` | 3,299,284 | 125,616 | 149,696 | 38 | 45,448 |

### 烧录范围

数据写入范围与擦除范围均含起点，尾地址为开区间。每个负载烧录三个文件，共用前两项的布局。

| 文件或负载 | 字节 | 数据写入范围 | 擦除范围 | 扇区数 |
| --- | ---: | --- | --- | ---: |
| `bootloader/bootloader.bin` | 21,008 | `[0x000000, 0x005210)` | `[0x000000, 0x006000)` | 6 |
| `partition_table/partition-table.bin` | 3,072 | `[0x008000, 0x008c00)` | `[0x008000, 0x009000)` | 1 |
| `gagents_c3.bin`，Hello | 112,016 | `[0x010000, 0x02b590)` | `[0x010000, 0x02c000)` | 28 |
| `gagents_c3.bin`，I²C 探测 | 124,480 | `[0x010000, 0x02e640)` | `[0x010000, 0x02f000)` | 31 |
| `gagents_c3.bin`，双周期 | 112,768 | `[0x010000, 0x02b880)` | `[0x010000, 0x02c000)` | 28 |
| `gagents_c3.bin`，I²C 读寄存器 | 125,616 | `[0x010000, 0x02eab0)` | `[0x010000, 0x02f000)` | 31 |

Flash 布局的预留空间为 bootloader `0x000000` 起 32 KiB、分区表 `0x008000` 起 4 KiB、`nvs` 在 `0x009000` 起 24 KiB、`phy_init` 在 `0x00f000` 起 4 KiB，以及 factory 应用在 `0x010000` 起 1 MiB。

### 链接 RAM

主 SRAM 链接范围为 321,296 B。双周期负载的两个 2,048 B 静态栈和两个静态 TCB 已计入 `.bss`。各负载另用 RTC SLOW 60 B，其中 24 B 为 `.rtc_reserved`。Hello 和双周期的实板堆数据见统一对比，I²C 的运行时堆和各负载的栈峰值待测。 [Hello 实板堆](../../docs/benchmarks/hello.md#esp-idf-实板诊断) · [双周期实板堆](../../docs/benchmarks/periodic.md#esp-idf-实板诊断)

| 负载 | `.text`（B） | `.data`（B） | `.bss`（B） | 主 SRAM 链接余量（B） |
| --- | ---: | ---: | ---: | ---: |
| Hello | 31,140 | 5,760 | 3,832 | 280,564 |
| I²C 探测 | 35,612 | 5,812 | 4,024 | 275,848 |
| 双周期任务 | 31,148 | 5,776 | 8,136 | 276,236 |
| I²C 读寄存器 | 35,612 | 5,812 | 4,024 | 275,848 |

## 运行验证层级

| 层级 | 结果 |
| --- | --- |
| 交叉复核 | macOS 宿主和使用缓存 v6.0.2 工具镜像的 Linux ARM64 环境均以相同的 v6.0.1 SDK 源码构建。两个预检环境的 ELF、bootloader、分区表及应用镜像的 SHA-256 均与正式构建一致。 |
| ESP32-C3 QEMU | Hello 多次输出 `hello world`。双周期先输出 `ready`，先后观察到 A、B 的周期输出。I²C 探测 `0x48` 连续输出 `timeout` 并进入下一轮。 [模拟 UART 输出片段](../../docs/recovery/partial/qemu-smoke.log) |
| OrbStack 串口预检 | 在固定镜像内用映射的 PTY 读回 115200 8N1 合成行。IDF 的 dry-run 通过，生成的烧录命令引用 `@flash_args`。 [串口验证范围](serial/README.md#无板复测) |
| ESP32-C3 实板 | 固定镜像的 Hello 与双周期均通过实板烧录校验，采集了就绪时间和稳态输出。I²C 从机通信和总线波形待实板验收。 [C3 Hello 三路对比](../../docs/benchmarks/hello.md#c3) · [C3 双周期三路对比](../../docs/benchmarks/periodic.md#c3) |
| Mac I²C 固件模拟 | 固定镜像构建的 `0x76/0xd0` 变体在 `esp-emu` v1.3.0 连续四轮报告 ACK 和 `0x60`。 [验证记录](../../docs/benchmarks/i2c.md) |

使用固定镜像中的 Espressif QEMU 9.2.2（`esp_develop_9.2.2_20250817`），每个负载用 `./idf.sh exec timeout 6s idf.py -B build/<负载> qemu` 采集 UART。6 秒到期后 `timeout` 返回 124。QEMU 记录用于检查启动及输出序列，复位时延和真实总线交易使用实板采样。

## ESP32-C2 固定镜像构建

C2 沿用本文的官方镜像摘要与工具版本。两项使用 26 MHz 晶振、120 MHz CPU、DIO 30 MHz 4 MiB Flash、UART0 74880 8N1。运行 `./idf.sh build --target esp32c2 hello` 和 `./idf.sh build --target esp32c2 periodic` 后，在本目录用 `shasum -a 256 -c artifacts.esp32c2.sha256` 校验。 [构建与报告命令](README.md) · [C2 产物 SHA-256](artifacts.esp32c2.sha256)

| 负载 | ELF（B） | 应用镜像（B） | 烧录文件合计（B） | 4 KiB 物理擦除扇区 | 主 SRAM 已用／链接余量（B） |
| --- | ---: | ---: | ---: | ---: | ---: |
| Hello | 2,560,320 | 107,552 | 130,256 | 33 | 36,534 / 154,810 |
| 双周期 | 2,564,488 | 108,128 | 130,832 | 33 | 40,854 / 150,490 |

两项均含从 `0x000000` 写入的 19,632 B bootloader 和从 `0x008000` 写入的 3,072 B 分区表。应用从 `0x010000` 起写，Hello 的写入尾地址为 `0x02a420`，双周期为 `0x02a660`，两者擦除上界为 `0x02b000`。factory 分区预留 1 MiB。主 SRAM 链接窗口为 191,344 B，双周期两块静态任务栈已计入占用。 [C2 Hello 三路对比](../../docs/benchmarks/hello.md#4-mib-c2) · [C2 双周期三路对比](../../docs/benchmarks/periodic.md#4-mib-c2)
