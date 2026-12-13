# 首轮基础负载的测量方法与构建校验

[返回基准对比索引](../benchmarks.md) · [Hello World](hello.md) · [双周期任务](periodic.md)

## 测量与复测

- **构建。** 裸机和内核使用 Clang/LLD 13.0.1、`rv32imc`、`ilp32` 和 `-Os`，沿用 ROM 时钟设置。ESP-IDF 使用固定摘要的官方 v6.0.1 Linux ARM64 镜像、GCC 15.2.0、`MINIMAL_BUILD`、`-Os`、1000 Hz FreeRTOS tick 和 INFO 日志。 [裸机构建](../../README.md#构建) · [内核构建](../../kernel/README.md#构建和复测) · [ESP-IDF 构建](../../comparators/esp-idf/README.md#固定镜像与复测构建)
- **Flash。** 烧录文件合计包含应用及所需的 bootloader 和分区表。擦除扇区按各文件覆盖的 4 KiB 范围取并集。ESP-IDF 两板均预留 1 MiB factory 分区，实测用 macOS 原生 esptool 5.3.dev3 按容器的 `flash_args` 烧录，测后回读确认恢复了 Flash 开头 192 KiB。 [布局与链接统计](../../comparators/esp-idf/measurements.md) · [实板串口路径](../../comparators/esp-idf/serial/README.md)
- **RAM。** 裸机和内核的 15,360 B 主 SRAM 链接窗口含加载段、BSS、预留栈和对齐，两者均无堆。裸机预留 4,096 B 栈，内核 Hello 和双周期分别预留 2,048 B 和 3,072 B。两板的内核 Hello 相对裸机多 640 B 应用镜像，窗口内少用 1,184 B。双周期多 624 B 镜像，窗口内少用 164 B。ESP-IDF 的链接窗口随芯片而变，双周期的两块 2,048 B 静态任务栈已计入链接统计。运行时堆另有实板测量。
- **时序。** 每个负载测 20 次 `EN` 复位及每路 30 个稳态间隔。启动时延取主机请求释放 `EN` 至匹配行首字节到达的时间，匹配行是 `hello world` 或 `ready`。抖动取相邻输出间隔的峰峰值。结果包含 USB 与主机调度，统计使用未舍入样本，CSV 保留三位小数。板上亚毫秒时序可直接采集 `EN` 与 UART0 TX 波形。

`make timing` 测已烧录的 Hello，双周期加 `PERIODIC=1`，C2 加 `BOARD=esp8684-devkitc-02`。`STARTUP_SAMPLES` 和 `INTERVALS` 可调整样本数。A／B 的首次释放时延及栈峰值待单独测量。 [串口与测量命令](../../README.md#烧录并观察串口)

## ESP-IDF 实板诊断

使用独立诊断镜像。从第 3 行到第 13 行的 `hello world` 或 `tick B` 取样，主 SRAM 堆统计扣除 RTC 堆。FreeRTOS 非 Idle 时间是调度统计。裸机和内核等待时轮询 SYSTIMER，三路统一的 CPU 忙闲待测。 [诊断构建与取样](../../comparators/esp-idf/README.md#堆和调度诊断)

整板平均电流待外部测量。可用支持数据透传的 USB 电流表，在相同供电和采样窗口下测量，读数包含板载转串口、电源 LED 和 LDO。

## 构建回归与产物校验

- **C3。** 板卡配置重排后，裸机和内核的 Hello、双周期四份镜像与 `4ee4880` 逐字节一致。C2 移植验收核对了四份 C3 I²C 镜像，结果也与该基线一致。四个 C3 内核样例通过 Espressif QEMU 9.2.2。 [内核回归命令](../../kernel/README.md#构建和复测)
- **C2。** 裸机和内核的八份 2／4 MiB ROM 镜像均与 esptool 5.3.dev3 独立打包结果逐字节一致。2 MiB 验证覆盖离线构建和打包。4 MiB 另通过实板烧录校验、复位及 UART 采集，裸机 Hello 验证了省略 `PORT` 的自动选口。实板的 eFuse 与 JEDEC `c8 40 16` 均确认 4 MiB。 [板卡与容量探测](../../README.md#esp8684-devkitc-02) · [四个样例的烧录及 UART 日志](../data/c2-boot-uart.txt)

以下为上述工具链对应的裸机和内核 ROM 镜像校验值。

| C3 ROM 镜像 | SHA-256（重排前后一致） |
| --- | --- |
| 裸机 Hello | `f8b7b7f60453a7851016e0200280f13e7d7ee10195e573c2223e7f65cce42fdd` |
| 裸机双周期 | `208b476975b020d026635f762fde8dfc95c57da357769008ef682213dfd3b753` |
| 内核 Hello | `d9c47dbe93767928970e5ee14a1e5d753d79cd7e206e7ecf08f64bb297cc38af` |
| 内核双周期 | `1a2d723623f2466eb9cdc309f74344646f89d3046edb90f35f4806e9b158c7a5` |

| C2 ROM 镜像 | 2 MiB SHA-256 | 4 MiB SHA-256 |
| --- | --- | --- |
| 裸机 Hello | `ffb6ffc4e059accefc81f6c3b1695b86d49d3b2ac19bc4623283f5fecf30de76` | `5f4d1a2338fc20164d6402564c5da0390af2e464f3fca2e8923512697599d3d2` |
| 裸机双周期 | `33b1d6b6c8e05f91d8a696da1607c5eb0f82364aa336b1c43c83e45b37e029e4` | `dd3ddc95bf775064f1ccf08c28ee402d551f1ace33b4075433d1456f275718d8` |
| 内核 Hello | `463f594a4dff253cebc13b91ede3d07ad01b02e8737ff9edc6491781d70a1b46` | `a104a2ee1f8df2dfe4e373dd35406ce608efe602cf1589e5f40ea806b49d37dc` |
| 内核双周期 | `ba9d1d5d766d4f2330a30bd195f552bcf65f4b446c3ef0d8bb4b52da85ce8808` | `461080a900e6d22d734bbfb20124f5ca11c36ce1147de90c8a2d667d454dbf14` |

早期 `-Og` 对照及镜像逐字节复测的完整命令可用 `git show 137d459:docs/benchmarks.md` 查阅。Clang/LLD 20.1.1 的历史补测见 `e64a891`。
