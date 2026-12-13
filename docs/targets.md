# 多芯片与板卡配置

先用 ESP32-C3-DevKitC-02U 和 ESP8684-DevKitC-02 验证这套结构。构建入口只需要一个 `BOARD`。板卡配置选定芯片，芯片配置选定编译目标和底层实现。`PORT` 独立选择当前连接的串口。

## 目录和职责

```text
boards/
  esp32-c3-devkitc-02u/board.mk
  esp8684-devkitc-02/board.mk
soc/
  esp32c3/{soc.mk,memory.ld}
  esp32c2/{soc.mk,memory.ld}
firmware/
kernel/
tools/
comparators/esp-idf/
```

| 位置 | 内容 |
| --- | --- |
| `boards/<board>/board.mk` | `SOC`、实际模组的 Flash 容量与模式、应用串口波特率和复位方式。固件用到板载引脚时，在同板目录加 `board.h`。 |
| `soc/<soc>/soc.mk`、`memory.ld` | ISA、ABI、芯片专用源文件、可用 SRAM 范围和总线别名。UART、定时器、看门狗等芯片专用实现随 SoC 放置。 |
| `firmware/`、`kernel/` | 裸机和内核各自的入口、示例、链接段与栈布局。两者引用同一份芯片内存图。内核调度和 RISC-V 上下文切换留在内核。 |
| `tools/` | Rust 烧录工具保留 `c3tool` 入口，按 SoC 选择镜像头及 ROM 协议。同一份芯片描述供打包与烧录使用。板卡参数由 Make 传入。 |
| `comparators/esp-idf/` | 独立的官方对照构建，沿用固定容器和每个负载的配置。 |

配置沿用 Make、C 头文件和链接脚本。每个值在一个位置维护，经构建参数传给其他使用方。第一批板卡配置只填写构建、运行和烧录要用的字段。例如当前 C3 的 `board.mk` 可从以下字段开始。

```makefile
SOC := esp32c3
override FLASH_SIZE_MIB := 4
CONSOLE_BAUD := 115200
```

ESP8684-DevKitC-02 有 2 MiB 和 4 MiB Flash 模组版本。首次写入前通过授权的串口运行 `make probe`，读取实际 ROM 芯片 ID 和 eFuse 容量。用 `FLASH_SIZE_MIB` 指定读取到的容量。C2 下载使用 115200 波特，ROM 启动日志和应用 UART 使用 74880 波特。 [C2 Hello 实板记录](benchmarks/hello.md#4-mib-c2) · [C2 双周期实板记录](benchmarks/periodic.md#4-mib-c2) · [C3 开发板指南](https://docs.espressif.com/projects/esp-dev-kits/en/latest/esp32c3/esp32-c3-devkitc-02/user_guide.html) · [C2 开发板指南](https://docs.espressif.com/projects/esp-dev-kits/en/latest/esp32c2/esp8684-devkitc-02/user_guide.html) · [C2 串口指南](https://docs.espressif.com/projects/esp-idf/en/stable/esp32c2/get-started/establish-serial-connection.html)

## 构建和烧录入口

默认板卡为 C3。构建保留 `PERIODIC=1`、`SAMPLE=...`、`BUILD=...` 和 `PORT=...`。以下示范 4 MiB 的 C2 模组。

```sh
make BOARD=esp8684-devkitc-02
make probe BOARD=esp8684-devkitc-02 PORT=/dev/cu.usbserial-110
make run BOARD=esp8684-devkitc-02 FLASH_SIZE_MIB=4 PORT=/dev/cu.usbserial-110
make run BOARD=esp8684-devkitc-02 FLASH_SIZE_MIB=4 PORT=/dev/cu.usbserial-110 PERIODIC=1
make -C kernel BOARD=esp8684-devkitc-02 SAMPLE=ticks
```

产物按板卡、实现和示例隔离，位于 `build/<board>/<bare|kernel>/<sample>/`。C2 镜像用 `2mib/` 或 `4mib/` 区分 Flash 容量，C3 I²C 产物用地址和寄存器区分。打包检查 ELF 地址并写入目标芯片标识。擦写前核对所选目标、镜像标识和板上 ROM 报告的芯片类型。多个串口无法唯一选定时用 `PORT`，`monitor` 只收串口。

## 移植顺序

1. 提取 C3 板卡和芯片配置，用首轮 Clang/LLD 13.0.1 参数重建。以 Hello 和双周期的 C3 烧录镜像逐字节一致为目录重排的验收条件。
2. 增加 C2 的芯片与板卡配置，先完成裸机 Hello 的编译、打包、自动烧录和串口输出。实板核对链接地址、Flash 容量、复位和 UART。
3. 在 C2 上复用双周期负载，再移植最小内核，按已有的 `ready` 与 A／B 周期口径验收。I²C 实板验收另需从机、上拉和波形采样设备。 [C3 双周期基线](benchmarks/periodic.md#c3) · [I²C 后续验收](phase-1.md#i²c-后续实板验收)

## C2 无线移植检查

- **先核对板卡和装载。** 复用已验收的 C2 ECO4 启动、64 KiB XIP 映射和中断入口。4 MiB 无线镜像要求 ROM ID `12`、ECO4（v2.0）或更新，典型配置为 26 MHz 晶振、120 MHz CPU、DIO 30 MHz、下载 115200、应用 UART 74880。写前用 eFuse 和 JEDEC 核对容量，按本轮镜像段重新计算最高 4 KiB 擦除上界，双读备份并在恢复后逐字节回读。 [C2 Station 构建与恢复](../kernel/README.md#c2-wi-fi-station) · [裸机与内核实板基线](benchmarks/phase-1-baseline.md)
- **保留已修好的 Wi-Fi 共存回调。** C2 ECO4 的事件 `15` 传入默认 TX PTI `1`。此前自研版清零后，Station 能扫描到热点，但目标认证帧进入 TX 队列后超时。保留 ROM 输入后，正式 Station 通过实测。SoftAP 沿用 C2 专用无线库、PHY 和这条回调，再单独验证 AP 发帧。历史 `WIFI_C2_LP_CLOCK=1` 对照未恢复关联。 [默认回调实现](../kernel/wifi/os.c) · [PTI 单变量实测](benchmarks/wifi-c2.md#tx-pti-单变量复测) · [慢时钟复测](benchmarks/wifi-c2.md#低功耗时钟对照)
- **核对无线地址实际生效。** C2 BLE 曾已报告 Controller 与广播就绪，手机仍搜不到，直到在 PHY 和基带就绪后设置并读回公开地址才通过。SoftAP 应按目标配置核对 `WIFI_IF_AP`、Authenticator、netif MAC 与实际 beacon 的 BSSID 一致，并用同一客户端确认可见。C2 自研现有接口 `1` 用 eFuse 基址末字节加一，对应固定 ESP-IDF 的四通用地址配置，仍须在 AP 实板核对。日志可记录匹配结果。 [C2 BLE 实板经验](../kernel/ble/README.md#4-mib-c2-构建与实板记录) · [C2 MAC 适配](../kernel/wifi/radio_c2.c)
- **按层确认无线链路。** 同板同客户端先跑固定 ESP-IDF 阳性对照。SoftAP 分别留存 AP 就绪、客户端连接、新 DHCP 租约与同轮 UDP nonce 回包。通用 TX 中断只能说明中断活动，目标帧完成需核对该帧的硬件状态或客户端证据。移植后重建既有 C3 与 C2 的无线镜像作回归。 [C2 Station MAC 探针](benchmarks/wifi-c2.md#mac-层探针) · [C3 SoftAP 同口径实板记录](data/c3-wifi-softap-verification.txt)
