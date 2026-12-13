# NimBLE GATT Server

目标板为 4 MiB ESP32-C3-DevKitC-02U 和 4 MiB ESP8684-DevKitC-02。无线镜像分别要求 C3 v0.3 或更新、C2 v2.0 或更新。ROM 从 Flash `0x0` 加载启动段，自研入口映射 64 KiB Flash MMU 页、初始化 `.data` 和 `.bss`，再进入 GAgent 协作调度。Controller、NimBLE Host 分别运行在两个任务上。每次启动执行完整 PHY 校准，校准数据存于 RAM。

## 构建

使用 Espressif GCC `esp-15.2.0_20251204`、esptool `v5.3.dev3`、Python 3.8+ 和带子模块的 ESP-IDF v6.0.1 源码目录。从仓库根目录运行。

```sh
make -C kernel/ble gatt-server controller-probe \
  CROSS=/path/to/riscv32-esp-elf/bin/riscv32-esp-elf- \
  ESPTOOL=/path/to/esptool IDF_SOURCE=/path/to/esp-idf-v6.0.1

# 4 MiB ESP8684-DevKitC-02
make -C kernel/ble BOARD=esp8684-devkitc-02 FLASH_SIZE_MIB=4 \
  boot-probe controller-probe gatt-server \
  CROSS=/path/to/riscv32-esp-elf/bin/riscv32-esp-elf- \
  ESPTOOL=/path/to/esptool IDF_SOURCE=/path/to/esp-idf-v6.0.1

make -C kernel/ble test-boot \
  CROSS=/path/to/riscv32-esp-elf/bin/riscv32-esp-elf- \
  ESPTOOL=/path/to/esptool QEMU=/path/to/espressif/qemu-system-riscv32
```

产物按板卡分别保存于 `build/esp32-c3-devkitc-02u/kernel/ble/` 和 `build/esp8684-devkitc-02/kernel/ble/4mib/`，各有对应 ELF 和链接 map。`test-boot` 使用 Espressif QEMU 验证 C3 启动，C2 启动用实板验证。

| 镜像 | 可观察结果 |
| --- | --- |
| `boot_probe.bin` | 输出 XIP、DROM、数据和 BSS 就绪，再输出软件中断已送达及任务已唤醒。 |
| `controller_probe.bin` | 输出 PHY 校准、Controller 启用和 VHCI 的 HCI Reset 成功响应。两块板的实际回包见各自的实板记录。 |
| `gatt_server.bin` | 启动 NimBLE Host，广播 GATT 服务，连接后处理 ATT 读取。 |

构建 `gatt-server` 时添加 `BLE_DIAG=1`，内存诊断镜像会写入同一板卡输出目录下的 `diag/`。首次成功启动广播约 1 秒后，UART 输出一行 `BLE_RAM free_bytes=… largest_block=…`。测量期间保持广播且不建立连接。两项均按固定堆里无需扩展即可分配的空闲块净载荷统计，分别报告总字节和最大单块。链接窗口剩余的 SRAM 尚未加入分配器，单独统计。

### 源码与链接输入

- ESP-IDF 固定在 `8c19b156084a0753687347cca1f5355782893533`。构建编译目标芯片的 `phy_init_data.c` 和 Bluetooth `porting/mem/os_mempool.c`，并使用 C3 ECO3 或 C2 ECO4 的公开 ROM 符号。文件许可证保留于来源目录。 [ESP-IDF v6.0.1](https://github.com/espressif/esp-idf/tree/v6.0.1)
- NimBLE Host 固定在 `7075927f97c648af650a288e94a8c80dd7f00c27`。编译 Host、GAP/GATT、缓冲池和 HCI transport 源码，随源保留 Apache-2.0 `LICENSE` 和 `NOTICE`。GAgent 提供 NPL、调度、VHCI 和 IRQ 适配。 [NimBLE Host 修订](https://github.com/espressif/esp-nimble/tree/7075927f97c648af650a288e94a8c80dd7f00c27)
- C3 Controller 使用 `libbtdm_app.a`，修订 `ebd6043a8e3c3bbde45ee483895303b9c1229ab5`。C2 使用 `libble_app.a`，修订 `a1e63f9079c48dbb01033f7930ba09f9336ea6ca`。两板的 PHY 和基带均使用各自的 `libphy.a`、`libbtbb.a`，子模块修订 `ac744ff2c5c39c63f8cdd503d4074905647fdbb6`。构建核对源码提交和实际链接归档的 SHA-256。 [构建核验脚本](check_sources.py)
- BLE-only 链接中，C3 的 `coex_pti_v2` 来自 `libbtbb.a`，C2 使用掩膜 ROM 的符号。`phy_printf` 解析到掩膜 ROM 的 `ets_printf`。自研链接图的输入是该目标的三份无线归档、自研对象、开源源码对象和 GCC 运行时。 [官方 GATT 示例](https://github.com/espressif/esp-idf/tree/v6.0.1/examples/bluetooth/ble_get_started/nimble/NimBLE_GATT_Server)

## 实板复测

确认串口可独占使用、板载或外接天线已就绪，并核对 C3 ROM ID 5 或 C2 ROM ID 12 和 4 MiB Flash。用 `esptool --chip esp32c3 image-info` 或 `esptool --chip esp32c2 image-info` 核对待写镜像。应用串口分别为 115200 和 74880，均用 8N1。写入地址为 `0x0`，擦除上界为镜像大小向上取整到 4096 字节。首次写入前至少双读该范围并逐字节比较，保存原 Flash 与 SHA-256。结束后写回原始备份，再回读核对并检查原应用串口。Flash 擦写由 esptool 完成，应用运行使用 RAM 缓冲与池。

1. 用 BLE GATT 客户端扫描，找到可连接广播 `GAgents-C3` 或 `GAgents-C2`。
2. 连接并发现心率服务 `180D`，再发现可读特征 `2A37`。
3. 读取并保存原始值 `00 48`。首字节是标志，第二字节为 72 bpm。板上 UART 同时记录连接和 `BLE ATT read: conn=… uuid=2A37 value=0048`。

保留客户端的广播、连接、发现、原始读值和同轮 UART 日志。QEMU 启动探针用于验证装载和中断。

## C3 构建与实板记录

| 项目 | 结果 |
| --- | --- |
| GATT 镜像 | 276932 字节，SHA-256 `74b1b5c6e8f0988c371fdd6f7baddbd54c8e5cd0f4255474e536bb4a647549e3`。写入地址 `0x0`，最高擦除上界 `0x44000`。独立输出目录重建后镜像逐字节一致。 |
| GATT RAM 链接布局 | IRAM 16336 B，初始化数据 1844 B，BSS 54796 B 含 49152 B 堆，任务栈 10240 B，调度栈 4096 B。经共享 SRAM 别名和对齐后，从 `0x3fc80400` 至栈顶 `0x3fc95920` 共预留 87328 B。 |
| 启动探针 | Espressif QEMU 9.2.2 与 C3 v0.4 实板均通过 XIP、DROM、数据、BSS、中断与调度检查。用 Espressif Clang/LLD 20.1.1 重建的 C3 Hello、双周期、两项 I²C 样例通过 QEMU 回归。 |
| Controller | C3 校准及 Controller 启用通过，VHCI 记录 `01 03 0c 00` 和成功返回 `04 0e 04 05 03 0c 00`。字节 `05` 表示本次返回的命令额度。 |
| Host 启动 | C3 串口输出 `NimBLE Host: event loop` 和 `BLE advertising: name=GAgents-C3 service=180D characteristic=2A37 value=0048`。 |
| 手机端验收 | 用户扫描并连接 `GAgents-C3`，在服务 `180D` 下读取特征 `2A37`，确认原始字节为 `00 48`。同轮 UART 记录 `BLE connected: conn=1` 和 `BLE ATT read: conn=1 uuid=2A37 value=0048`。 |
| 恢复 | 首 `0x90000` 写回原始双读备份并逐字节回读一致，SHA-256 为 `30f3ee92683876192c1700296400f6e084161f0774900317da20629e0cf66fa8`。原固件连续输出六行 `hello world`，随后释放串口。 |

实板从单段 ROM 启动。首份 Controller 镜像在 PHY 的 `ram_iq_est_enable` 等待，补齐 40 MHz XTAL / 480 MHz BBPLL 配置后完成校准。初次启用 Controller 时，交换内存检查在 `emi.c:164` 读到 `0x0000`，预期 `0x1000`。在交换内存初始化前开启链路控制器时钟，并在 PHY 初始化后重新置位。交换内存 base3 在校准前后均为 `0x100222d8`，Controller 启用和 VHCI 通过。Host 启动按固定源码先分配 transport 与 MSYS 缓冲，再初始化缓冲池。

原始构建和串口记录在 `build/esp32-c3-devkitc-02u/kernel/ble/`，其中 `clean-build.log` 为独立重建和 QEMU 启动检查，`qemu-regression.log` 为原内核回归，`board-boot.W37AYyRL/probe-uart.log` 为实板启动探针，`board-vhci.FnYdZ2mt/probe-uart.log` 为 Controller HCI，`board-gatt.7xF49aaf/probe-uart.log` 为完整 GATT 镜像串口。

## 4 MiB C2 构建与实板记录

ESP8684-DevKitC-02，ESP8684H v2.0，26 MHz 晶振，ROM ID `12`。eFuse 与 JEDEC `c8 40 16` 均确认 4 MiB Flash。采用 DIO 30 MHz、下载波特率 115200、应用串口 74880 8N1。

| 项目 | 结果 |
| --- | --- |
| GATT 镜像 | 208,344 B，从 `0x0` 写入，最高擦除上界 `0x33000`。SHA-256 `68eba8662065ecb9b41344651e416352146bcb6fc9b3c15f2cf41fab44299e0d`。两个独立构建逐字节一致。 |
| GATT RAM 链接布局 | IRAM 7,488 B，初始化数据 1,256 B，BSS 64,952 B，任务栈 10,240 B，调度栈 4,096 B。共享 SRAM 窗口及对齐合计 88,048 B。 |
| 启动探针 | 实板输出 `XIP, DROM, data and BSS ready` 与 `interrupt delivered and kernel task woke`。 |
| Controller | 全量 PHY 校准与 Controller 启用通过。VHCI HCI Reset 返回 `04 0e 04 01 03 0c 00`。 |
| Host 启动 | 实板串口输出 `NimBLE Host: event loop` 与 `BLE advertising: name=GAgents-C2 service=180D characteristic=2A37 value=0048`。 |
| 手机端验收 | 2026-12-05 通过。手机扫描到并连接 `GAgents-C2`，在服务 `180D` 下读取特征 `2A37`，确认原始字节为 `00 48`。同轮 UART 记录 `BLE connected: conn=1` 和 `BLE ATT read: conn=1 uuid=2A37 value=0048`。 |
| 恢复 | 官方例程和诊断试验分别回读首 `0x76000` 和 `0x63000` 字节，与原备份逐字节一致。手机复测后恢复并回读首 `0x60000` 字节，与原始双读备份逐字节一致，SHA-256 为 `7e736c0d30315895f34a79bf7175e0a05f4d608a352ab6ddc31126651d318c1c`。原应用 `gagents_c2` 输出 `ready`，串口已释放。 |
| C3 回归 | 地址修正后独立重建的三个 C3 BLE 镜像与移植前逐字节一致，C3 启动探针通过 Espressif QEMU。日志位于 `build/c2-ble-integration/final-c3-regression.QiwheZRQ/build-and-qemu.log`。 |

C2 Controller 使用独立的 ROM NPL 对象和 MSYS 缓冲池，VHCI 适配将数据复制到 NimBLE Host 自己的池。初始化 Controller 后先注册接收回调，再启动 Controller 任务。任务进入首次事件队列等待后，Host 才发送第一条 HCI 命令。公开广播地址在 PHY 校准开启基带时钟且初始化基带后写入，确保 ROM setter 能写到公开地址槽。

地址修正版的构建日志在 `build/c2-ble-integration/acceptance-address.jB4qczEa/build.log`。首次上板的 HCI Reset 和 GATT 启动记录在 `build/c2-ble-integration/board-address-acceptance.VkKjYFcg/`，当轮手机窗口超时，macOS CoreBluetooth CLI 因缺少蓝牙授权在扫描前退出。手机通过复测的原始确认 `phone-result.txt` 和全程串口 `gatt-uart.log` 位于 `build/c2-ble-integration/board-address-phone-retest.obQyDHYR/`。

### C2 广播诊断

| 实验 | 同板串口结果 |
| --- | --- |
| 自研 ECO4 基线与链路时钟 A/B | 只在 B 版于 Controller 初始化前打开 `0x60026014` 的位 16、17。两版寄存器分别为 `0xfffcefbf`、`0xffffefbf`，低功耗计数均约 40 kHz，约 500 ms 内 LP_TIMER（源 7）和 BT_MAC（源 4）各发生 24 次。两版均写于 `0x0`，擦除上界 `0x33000`。 |
| 官方 v6.0.1 ECO4 诊断构建 | 固定 26 MHz、4 MiB、关闭软件共存。广播间隔 500–510 ms，约 500 ms 内两路中断各发生 3 次。LP 分频及 ETM 配置与自研版相同。`0x60026014` 为 `0xffffffdf`。应用从 `0x10000` 装载，应用 SHA-256 `18d68593fab764516fcb6f7bc1cab87b451ea1d1bfe4d077ee20e4d0faf54b03`，试验擦除上界 `0x63000`。 |
| 自研发射功率对照 | C2 Controller 的 `ble_ll_tx_pwr_dbm` 从 `0` 调为官方默认 `9`。镜像 SHA-256 `b9ccdac00a3b29d7f41d9ad6b3da94c34a74ee03cba57eb248ef200f1d4be275`，擦除上界 `0x33000`。实板 HCI Reset 与 Host 广播启动成功，手机仍未找到 `GAgents-C2`。日志位于 `build/c2-ble-integration/board-power.91R9jzd1/`。 |
| 自研与官方基带状态对照 | 广播间隔均固定为 500 ms。3 秒内两版的 LP_TIMER 和 BT_MAC 均各发生 18 次。两版每次 BT_MAC 都读到 `0x6004530c=0x00040000`、`0x60045304=0x000c1000`，基带序列结束状态 `0x60045120=1`。自研在时钟初始化前读到 `0x600c0058=0x000a8000`，CPU 此时走 XTAL，实际进入 BBPLL 校准分支。原始寄存器和镜像 SHA-256 位于 `build/c2-ble-integration/board-tx-isr.a4gnNhvb/`。 |
| 自研完整 modem 门控对照 | 在 `9 dBm` 候选上，参照官方和 `esp-hal`，在 Controller 初始化前对 `0x60026014` 应用启动掩码 `0x00fb9fcf`。镜像 SHA-256 `d6e4c46d52db7111dc9127462cc9aeb65ca5b2554ef4e44290b3510a13fb2134`，擦除上界 `0x33000`。HCI Reset 与 Host 广播启动成功。手机测试窗口内未收到扫描结果，串口未见连接或 ATT 读取。原始记录位于 `build/c2-ble-integration/board-modem.pWVcAcpA/`。 |
| 广播信道对照 | 自研和官方的 18 条序列结束样本均按 37、38、39 循环，`rfidx` 均为 62。自研 18 条、官方 16 条的 `busy` 为 1，官方另外两条呈现不同的收发状态，`busy` 为 0。空口载频仍待接收端验证。基带 TX、RX 与扫描响应地址寄存器保存共享 SRAM 地址的低 20 位。原始记录、镜像 SHA-256 位于 `build/c2-ble-integration/board-tx-pdu.8Im2aSna/`。 |
| 基带广播缓冲 | 按共享 SRAM 地址还原 DMA 指针后，自研广播缓冲记录 `00 19 02 01 06 03 03 0d 18 0b 09 47 41 67 65 6e 74 73 2d 43 32`，分别对应 `ADV_IND`、总长 25、标志 `06`、UUID `180D` 和本地名称 `GAgents-C2`。6 字节 AdvA 由 PHY 的地址槽提供。官方对照为 `ADV_IND` 和本地名称 `NimBLE_GATT`，使用相同缓冲格式。原始字节和镜像 SHA-256 位于 `build/c2-ble-integration/board-tx-pdu-decoded.uJUXDssp/`。 |
| 自研基带地址 | 首个 BT_MAC 中断的公开地址槽 `0x6004580c/10` 和选择器 `0x60045828` 均读到 0。广播访问地址为 `0x8e89bed6`，CRC 初始值为 `0x555555`。控制器软件地址写入早于 PHY 时钟开启。原始记录位于 `build/c2-ble-integration/board-phy-address.AnxDhSLZ/`。 |
| 地址设置顺序修正 | 把公开地址设置移至 PHY 校准与基带初始化之后，地址槽在设置后和 Host 启动广播后均与该板的公开地址一致，地址选择器仍为 0。官方同板基带中断也读到相同地址。原始记录位于 `build/c2-ble-integration/board-phy-address-ab.m7DtSRj7/`。 |

链路时钟和官方低功耗计数的串口原始记录分别位于 `build/c2-ble-integration/esp8684-devkitc-02/kernel/ble/4mib/board-clock-ab.kffmhEtM/{base,gate}-uart.log` 和 `build/c2-ble-integration/board-eco4-trace.XaYIwDX0/reference-uart.log`。各轮诊断均按原字节恢复并逐字节回读，串口确认 `gagents_c2` 输出 `ready`。空口能否发现由手机复测确认。
