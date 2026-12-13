# GAgent 裸机示例

ESP32-C3 的片内 ROM 从 SPI Flash 加载固件。`firmware/start.S` 建立栈并进入 `firmware/main.c`。默认示例通过 UART0 循环输出 `hello world`，也可以构建硬件 I²C 主机示例。固件无需 ESP-IDF、RTOS 或 C 运行库。电脑端用通用 RISC-V 交叉工具链构建，镜像封装、烧录和串口监视由本项目的 Rust 工具 `c3tool` 完成。

自研 OS、[ESP-IDF 源码参考](docs/README.md#esp-idf-源码参考)、对照构建和测量文档从 [项目文档索引](docs/README.md) 进入。ESP8684-DevKitC-02 使用下面的 C2 构建与烧录入口。

## ESP8684-DevKitC-02

C2 的 ROM 下载使用 `115200 8N1`。板载 ESP8684-WROOM-02C 使用 26 MHz 晶振，应用沿用 ROM 启动日志的 `74880 8N1`。DTR 接 GPIO9，RTS 接 EN，板载 USB 转串口电路支持自动下载。 [C2 开发板指南](https://docs.espressif.com/projects/esp-dev-kits/en/latest/esp32c2/esp8684-devkitc-02/user_guide.html) · [模组规格书](https://documentation.espressif.com/esp8684-wroom-02c_datasheet_en.html) · [ROM 串口协议](https://docs.espressif.com/projects/esptool/en/latest/esp32c2/advanced-topics/serial-protocol.html) · [26 MHz 启动日志](https://docs.espressif.com/projects/esp-at/en/latest/esp32c2/Get_Started/Hardware_connection.html)

```sh
make BOARD=esp8684-devkitc-02
make BOARD=esp8684-devkitc-02 FLASH_SIZE_MIB=4
make probe BOARD=esp8684-devkitc-02 PORT=/dev/cu.usbserial-110
make run BOARD=esp8684-devkitc-02 FLASH_SIZE_MIB=4 PORT=/dev/cu.usbserial-110
make monitor BOARD=esp8684-devkitc-02 PORT=/dev/cu.usbserial-110
```

仅构建时默认生成 2 MiB 的 Hello 镜像。产物位于 `build/esp8684-devkitc-02/bare/hello/{2,4}mib/`。首次烧录前，用实际串口路径运行 `make probe`，确认 ROM 芯片 ID 为 12 并读取模组的 Flash 容量，再用 `FLASH_SIZE_MIB=2` 或 `4` 选择实际容量。烧录前工具会再次核对镜像、ROM 和 eFuse 容量。若只有一个 USB 串口候选，`make run` 可省略 `PORT`。 [C2 Hello 构建与实板记录](docs/benchmarks/hello.md#4-mib-c2)

裸机双周期用 `make run BOARD=esp8684-devkitc-02 FLASH_SIZE_MIB=4 PERIODIC=1` 烧录，用 `make timing BOARD=esp8684-devkitc-02 PERIODIC=1` 采集 `ready` 的启动时延和 A／B 的输出间隔。镜像位于同一板卡的 `bare/periodic/{2,4}mib/`。C2 也支持最小内核的 Hello 与双周期。 [内核入口](kernel/README.md#c2-构建与复测) · [C2 双周期构建与实板记录](docs/benchmarks/periodic.md#4-mib-c2)

## 开发板与接口

| 资源 | 开发板上的连接 |
| --- | --- |
| ESP32-C3-WROOM-02U | 32 位单核 RISC-V，最高 160 MHz，400 KB 片内 SRAM（含 16 KB Cache），8 KB RTC SRAM。板卡设计使用 4 MiB SPI Flash，`02U` 模组带外接天线座。 |
| Micro-USB | 给板子供电，数据经板载 CP2102N USB 转串口芯片接入 UART0，可用于烧录和接收输出。 |
| UART0 排针 | `TX` 是 GPIO21（J3-10），`RX` 是 GPIO20（J3-9）。 |
| BOOT / RESET | BOOT 将 GPIO9 拉低。按住 BOOT 时复位进入 ROM 下载模式，松开 BOOT 再复位则从 Flash 启动。 |
| 其他接口 | GPIO18 / GPIO19 是芯片原生 USB D− / D+，引出到 J3。板载可寻址 RGB LED 接 GPIO8。芯片还提供 SPI、I²C、I²S、TWAI、ADC、Wi-Fi 和 Bluetooth LE。 |

使用一根支持数据传输的 Micro-USB 线连接电脑即可。若只用外置 3.3 V USB 转串口适配器旁路观察输出，将适配器 RX 接开发板 TX，再连接两者的 GND。 [开发板使用指南](https://docs.espressif.com/projects/esp-dev-kits/zh_CN/latest/esp32c3/esp32-c3-devkitc-02/user_guide.html) · [原理图 V1.1](https://dl.espressif.com/dl/schematics/SCH_ESP32-C3-DEVKITC-02_V1_1_20210126A.pdf) · [模组规格书](https://documentation.espressif.com/esp32-c3-wroom-02_datasheet_en.pdf)

## 构建

在 macOS 或 Linux 上需要 `make`、Rust 和 Cargo、支持 `riscv32` 的 Clang，以及链接器 `ld.lld`。Cargo 首次构建时会下载锁定的串口与校验依赖。已安装这些工具时，直接执行 `make`。 [LLVM](https://formulae.brew.sh/formula/llvm) · [LLD](https://formulae.brew.sh/formula/lld)

```sh
brew install llvm lld
export PATH="$(brew --prefix llvm)/bin:$(brew --prefix lld)/bin:$PATH"
make
```

已有其他版本的 LLVM 时，可以用 `make CLANG=/path/to/clang RISCV_LD=/path/to/ld.lld` 指定工具路径。使用 LLVM 13 时加上 `MARCH=rv32imc`。

默认 `BOARD=esp32-c3-devkitc-02u`。Hello 的 ELF 和 ROM 镜像位于 `build/esp32-c3-devkitc-02u/bare/hello/`，双周期产物位于同一板卡的 `bare/periodic/`。主机工具位于 `build/host-tools/release/c3tool`。可用 `BUILD=...` 指定构建根目录。

## 烧录并观察串口

**烧录会擦除 Flash 从 `0x0` 开始的首个 4 KiB 扇区，覆盖原有的启动镜像。** 如需恢复旧固件，先确认手头有可重新刷入的原固件和资料。刷入这份镜像后，ROM 直接启动裸机程序。

用支持数据传输的 Micro-USB 线接上开发板。

```sh
make run
```

工具自动选串口，通过 DTR/RTS 进入 ROM 下载模式，写入并通过 Flash MD5 校验后复位开发板。它保持串口连接，直接以 `115200 8N1` 显示启动日志及每秒一行的 `hello world`。按 `Ctrl+C` 退出。

只有一个 USB 串口候选时，工具直接使用它。有多个候选时，工具查询是否已有唯一一块 ESP32-C3 处于下载模式。无法唯一确定时，用 `make ports` 查看列表，再运行 `make run PORT=/dev/cu.usbserial-110`，将路径换成实际端口。

也可以单独操作。`make flash` 烧录并复位后退出。`make monitor` 自动连接唯一的 USB 串口候选，只接收串口输出。没有候选时会报错。有多个候选时会列出路径，并提示用 `make monitor PORT=/dev/cu.usbserial-110` 指定实际端口。

macOS 的 USB 串口通常以 `/dev/cu.usbserial`、`/dev/cu.SLAB_USBtoUART` 或 `/dev/cu.usbmodem` 开头，Linux 通常是 `/dev/ttyUSB*` 或 `/dev/ttyACM*`。如果系统识别到 CP210x USB 设备但没有串口，可检查 CP210x 驱动。 [Silicon Labs CP210x 驱动](https://www.silabs.com/software-and-tools/usb-to-uart-bridge-vcp-drivers?tab=downloads)

使用未连接 DTR/RTS 的外置串口转换器时，可以运行 `make run MANUAL=1`，按需加上 `PORT=...`。按住 **BOOT**，按下再松开 **RESET**，然后松开 **BOOT**。写入并校验成功后，单独按一下 **RESET** 启动固件。 [ESP32-C3 启动模式与自动下载电路](https://docs.espressif.com/projects/esptool/en/latest/esp32c3/advanced-topics/boot-mode-selection.html)

实板运行 `make run` 时，工具自动选中 `/dev/cu.usbserial-110`。烧录校验通过后，同一会话捕获了 ROM 的 Flash 启动日志和连续 10 行 `hello world`。

`make timing` 测量已烧录的 Hello World 固件的启动延迟和输出间隔。资源占用与测量方法见 [Hello World 对比](docs/benchmarks/hello.md)。

裸机双周期示例用 `make run PERIODIC=1`，然后用 `make timing PERIODIC=1` 分别采集 A、B 的间隔。自研 OS 的独立构建入口见 [内核说明](kernel/README.md)。

## UART 命令行

C3 的 UART0 为 115200 8N1，4 MiB C2 为 74880 8N1。烧录任一路独立 CLI 镜像后，用 `make console PORT=/dev/cu.…` 交互，C2 加 `BOARD=esp8684-devkitc-02`。按 Enter 发送命令，按 Ctrl-C 退出。只有一个 USB 串口时可以省略 `PORT`。构建、协议及实板采集命令见 [UART CLI](docs/uart-cli.md)。

## 硬件 I²C 主机示例

以下接线、构建和模拟使用默认的 ESP32-C3-DevKitC-02U。

I²C0 以标准模式 100 kHz 工作，SDA 是 GPIO4（J1-6），SCL 是 GPIO5（J1-7）。两脚与外部 JTAG 复用。接一个支持 3.3 V I/O 的 I²C 外设并共地（如 J1-5）。SDA 和 SCL 均为开漏，各自需要上拉到 3.3 V（如 J1-2）。短线且模块没有上拉时，可各用一只 4.7 kΩ 电阻。 [开发板排针](https://docs.espressif.com/projects/esp-dev-kits/en/latest/esp32c3/esp32-c3-devkitc-02/user_guide.html#header-block) · [Espressif I²C 指南](https://docs.espressif.com/projects/esp-idf/en/latest/esp32c3/api-reference/peripherals/i2c.html)

用 `I2C_ADDR` 指定规格书给出的 7 位地址（`0x08` 到 `0x77`），可用 `I2C_REG` 再指定一个 8 位寄存器地址。仅构建时用 `make` 加相同参数。示例每轮探测一次地址，收到 ACK 后用重复 START 读取一个字节。UART0 会分别输出 `ACK`、`NACK`、`timeout` 或 `bus error` 并继续下一轮。以 BME280 为例，SDO 接地时地址是 `0x76`，读取芯片 ID 寄存器 `0xD0` 预期得到 `0x60`。 [BME280 规格书，§5.4.1、§6.2](https://www.bosch-sensortec.com/media/boschsensortec/downloads/datasheets/bst-bme280-ds002.pdf)

```sh
make run I2C_ADDR=0x76 I2C_REG=0xd0
```

省略 `I2C_REG` 可只探测地址。I²C 镜像位于 `build/esp32-c3-devkitc-02u/bare/i2c/<地址>-<寄存器>/i2c.bin`，只探测时目录名只有地址。 [I²C 实板与模拟验证记录](docs/benchmarks/i2c.md)

裸机驱动使用 I²C0 硬件命令队列，轮询原始中断状态，以 16 MHz SYSTIMER 为总线空闲和事务完成设置 10 ms 软件期限。硬件或软件报超时后，复位并重新配置控制器，供下一轮尝试。 [驱动源码](soc/esp32c3/i2c.c) · [ESP32-C3 技术参考手册，第 28 章](https://documentation.espressif.com/esp32-c3_technical_reference_manual_en.pdf)

### 在 Mac 上模拟 I²C 外设

解压 Espressif `esp-emu` v1.3.0 的 `aarch64-apple-darwin` 发布包，保留随附的 ROM 文件。在仓库根目录用已有交叉工具链运行下列命令。 [官方发布包及 SHA-256](https://github.com/espressif/esp-emulator/releases/expanded_assets/v1.3.0)

```sh
make sim-i2c ESP_EMU=/绝对路径/esp-emu
```

命令构建并运行现有裸机与内核镜像，在虚拟 GPIO4／GPIO5 上接入地址 `0x76` 的寄存器模型。两版的虚拟 UART0 都应连续两轮报告 ACK，并从 `0xd0` 读到 `0x60`。本机串口仅用于实板烧录和 UART0 日志，实板 SDA／SCL 由排针引出。 [I²C 验证记录](docs/benchmarks/i2c.md)

## 启动和烧录流程

- 镜像只有一个 RAM 加载段。自写封装脚本从 ELF 取出指令和入口地址，加上 ESP32-C3 镜像头、段校验和和 SHA-256。镜像头设置 DIO、40 MHz 和 4 MiB。Flash 上只需 `0x0` 处的这份独立镜像。 [ESP32-C3 ROM 镜像格式](https://docs.espressif.com/projects/esptool/en/latest/esp32c3/advanced-topics/firmware-image-format.html)
- ROM 将代码加载到片内 SRAM 并跳到 `0x40380400`。汇编入口关闭中断、设置栈后跳到 C 主体。C 主体通过内存映射寄存器处理启动阶段的看门狗，轮询 UART0 的发送 FIFO 输出字节，并用芯片的 16 MHz 系统计时器控制一秒间隔。 [ESP32-C3 技术参考手册](https://documentation.espressif.com/esp32-c3_technical_reference_manual_en.pdf)
- 主机脚本通过 UART0 发送 SLIP 格式的 ROM 下载命令。它识别芯片、检查下载模式和 Flash 安全配置后写入镜像，并请 ROM 计算 Flash 中的数据 MD5，然后与本地镜像比较。 [ESP32-C3 ROM 串口协议](https://docs.espressif.com/projects/esptool/en/latest/esp32c3/advanced-topics/serial-protocol.html)

## 许可证

GAgent 的原创代码和文档采用 [MIT 许可证](LICENSE)。另有许可声明的文件及第三方依赖遵循各自的许可证。
