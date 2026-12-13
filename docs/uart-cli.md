# UART CLI

独立工作负载使用 UART0。ESP32-C3-DevKitC-02U 为 115200 8N1，4 MiB ESP8684-DevKitC-02 为 74880 8N1。三路共用同一份无堆 C 解析器。裸机轮询 UART FIFO，内核的独立协作式任务在收不到字节时睡眠 1 ms，ESP-IDF 应用任务等待官方 UART 驱动的 RX ring。 [C3 与 C2 构建和验证](benchmarks/uart-cli.md)

## 协议

UART RX 就绪后输出一次 `ready\r\n`。输入使用可打印 ASCII 和水平制表符，命令名区分大小写。每行最多 64 B，行结束可用 CR、LF 或 CRLF。响应均以 CRLF 结束。CRLF 作为单个结束符处理。

| 输入 | 单行响应 |
| --- | --- |
| `help` | `OK help \| echo <text> \| info \| uptime` |
| `echo <text>` | `OK <text>`。首个空格分隔命令，其后的字节原样返回。文本至少一个字节。 |
| `info` | `OK board=esp32-c3-devkitc-02u soc=esp32c3 baud=115200` 或 `OK board=esp8684-devkitc-02 soc=esp32c2 baud=74880`。 |
| `uptime` | `OK uptime_ms=<非负十进制整数>`。从 CLI 就绪起累计毫秒。 |

未知命令和空行返回 `ERR unknown-command`，参数错误返回 `ERR arguments`，非法字符返回 `ERR invalid-ascii`。超长行一直丢弃到结束符，再返回一次 `ERR line-too-long`。错误之后可直接发送下一条命令。三路均累加 32 位计时源的无符号差值以跨越回绕。裸机和内核读取 SYSTIMER 低位，ESP-IDF 读取 1000 Hz FreeRTOS tick，UART 空闲时每秒采一次 tick。

## 构建与模拟

裸机和内核正式对比沿用 Clang/LLD 13.0.1、`MARCH=rv32imc`、`ilp32` 和 `-Os`。ESP-IDF 沿用固定 ARM64 容器与 C3 配置。以下命令从仓库根目录运行。

```sh
make CLI=1
make -C kernel SAMPLE=cli
(cd comparators/esp-idf && ./idf.sh build cli && ./idf.sh build cli-diag)
make test-cli
cargo test --locked --manifest-path tools/Cargo.toml

qemu=/path/to/espressif/qemu-system-riscv32
python3 cli/tests/qemu.py --qemu "$qemu" build/esp32-c3-devkitc-02u/bare/cli/cli.bin
python3 cli/tests/qemu.py --qemu "$qemu" build/esp32-c3-devkitc-02u/kernel/cli/cli.bin
python3 cli/tests/qemu.py --qemu "$qemu" comparators/esp-idf/build/cli
```

4 MiB C2 使用同一工具链和固定容器。两份 ROM 镜像的 Flash 头用 esptool 5.3.dev3 独立打包验证。当前的 Espressif QEMU 9.2.2 与 esp-emu 1.3.0 支持这里使用的 C3 模拟，C2 的运行验证用实板。

```sh
make CLI=1 BOARD=esp8684-devkitc-02 FLASH_SIZE_MIB=4
make -C kernel SAMPLE=cli BOARD=esp8684-devkitc-02 FLASH_SIZE_MIB=4
(cd comparators/esp-idf && ./idf.sh build --target esp32c2 cli && ./idf.sh build --target esp32c2 cli-diag)
make test-cli BOARD=esp8684-devkitc-02
```

## 实板复测

在仓库根目录运行 `make ports`，将 `port` 设为目标板的串口路径，并关闭占用该端口的其他程序。裸机和内核分别用 `make flash CLI=1 PORT="$port"` 与 `make -C kernel flash SAMPLE=cli PORT="$port"`。ESP-IDF 使用 macOS 原生 esptool 5.3.dev3，在 `comparators/esp-idf/build/cli` 下按 `write-flash @flash_args` 烧录。诊断构建在 `build/cli-diag`。按两种 IDF 产物实际擦除上界，先双读并比较 Flash 的 `[0x0, 0x31000)`，测后用原始数据恢复并回读比较。 [现有复测路径](../comparators/esp-idf/serial/README.md#macos-串口备用路径)

```sh
make console PORT="$port"
make -s cli-check PORT="$port" > c3-cli-implementation.csv
```

退出交互后采样。每次在同板同口上从 RTS 释放 EN 的请求测到 `ready` 首字节及行结束，共 20 次。协议用例校验命令、行结束、ASCII、64 B 边界、错误后恢复及 uptime 递增。之后发送 200 次有 32 B 固定文本的 echo，每轮等回复后才发下一条。时间从主机调用写入前计到读到响应首字节及 LF 的时刻，含 USB 和主机调度。同一次主机读取中的字节共享到达时间。CSV 保存每笔结果和收发字节的十六进制。汇总使用中位数和最近秩 p95，另报错包和超时。发生错包或超时后，先复位以清理可能迟到的响应。

复测 C2 时，Make 命令加 `BOARD=esp8684-devkitc-02`，烧录再加 `FLASH_SIZE_MIB=4`，下载用 115200。IDF 在 `comparators/esp-idf/build/esp32c2/cli` 或其同级的 `cli-diag` 下用 `esptool --chip esp32c2 --port "$port" --baud 115200 write-flash @flash_args`。C2 正式和诊断镜像的擦除上界分别为 `0x2e000` 和 `0x2f000`，测前可双读首 192 KiB，测后恢复并回读验证。

ESP-IDF 诊断镜像单独烧录，用 `make monitor PORT="$port"` 采集 `DIAG_HEAP`。它记录驱动安装前后主 SRAM 堆的差值，以及就绪 100 ms 后主 SRAM 堆的已用和空闲字节。该镜像用于内存诊断。

## UART CLI 与双周期并发

并发镜像沿用四条 CLI 命令和行格式。UART0 发出 `ready\r\n` 后采样起点，任务 A 和 B 分别从 250 ms 和 1000 ms 开始，之后沿各自的绝对截止时间运行。输出为 `tick A 00000001\r\n` 和 `tick B 00000001\r\n`。每路序号是八位大写十六进制，从 1 开始，按 32 位回绕。序号对应名义截止时间。如果采样时已有多个截止到期，只发送最新一期，通过序号跳变标记跳过的期次。A 和 B 同时到期时发送次序由实现决定。所有 CLI 回复和节拍都通过同一整行发送入口，`uptime` 也一次提交。

裸机每处理至多 32 个 RX 字节就回查节拍。内核使用三个 1024 B 静态任务栈，CLI 每处理至多 32 字节主动让出调度，RX 空闲时睡眠 1 ms。两者使用 UART0 的 128 B RX/TX FIFO，无软件缓冲和流控。ESP-IDF 使用三个 2048 B 静态任务栈，CLI 优先级 1，节拍优先级 2。CLI 等待首字节，空闲时每秒醒一次，收到首字节后按队列现有数据非阻塞读取至多 31 字节。FreeRTOS tick 为 1000 Hz，UART RX ring 为 256 B，TX ring 为 0 B，RX FIFO 满阈值和 RX 超时阈值分别沿用 120 B、10 个 UART 符号周期。8N1、无软硬件流控。UART 驱动的 TX 互斥锁覆盖每次整行调用。

### C3 构建与模拟

从仓库根目录运行。正式裸机与内核产物使用 Clang/LLD 13.0.1、`MARCH=rv32imc`、`ilp32` 和 `-Os`。ESP-IDF 使用 [固定 v6.0.1 ARM64 容器](../comparators/esp-idf/README.md#固定镜像与复测构建)。

```sh
llvm=/path/to/llvm-13/bin
export CLANG="$llvm/clang" RISCV_LD="$llvm/ld.lld" MARCH=rv32imc
make CONCURRENT=1
make -C kernel SAMPLE=concurrent
(cd comparators/esp-idf && ./idf.sh build concurrent && ./idf.sh build concurrent-diag)
make test-cli
cargo test --locked --manifest-path tools/Cargo.toml

qemu=/path/to/espressif/qemu-system-riscv32
for image in build/esp32-c3-devkitc-02u/bare/concurrent/concurrent.bin \
             build/esp32-c3-devkitc-02u/kernel/concurrent/concurrent.bin \
             comparators/esp-idf/build/concurrent; do
    python3 cli/tests/qemu.py --qemu "$qemu" --concurrent "$image"
    python3 cli/tests/qemu.py --qemu "$qemu" --stress 25 --seconds 3 "$image"
done
```

### 实板采样与计分

按产物实际覆盖的扇区确定备份范围。确认独占目标板的串口后，核对 ROM、Flash 容量与当前启动输出，双读备份并比较。裸机和内核可用 `make flash CONCURRENT=1 PORT="$port"` 和 `make -C kernel flash SAMPLE=concurrent PORT="$port"`。IDF 从 `comparators/esp-idf/build/concurrent` 用宿主机 esptool 按 `write-flash @flash_args` 写入。独立诊断镜像位于同级 `concurrent-diag`。采样后恢复原始 Flash，回读逐字节比较并复位观察原启动输出。 [macOS 串口命令](../comparators/esp-idf/serial/README.md#macos-串口备用路径)

每次运行独占一个 TTY，从 EN 复位后持续读取，由独立写入线程按单调时钟发请求。发送从收到 `ready` 的行结束起第 2125 ms 开始，常规档每秒均匀排程。每次正式采分窗为 60 s，C3 的 25%、60%、90% 分别计划 76、182、273 条/s，按 115200 8N1 的每方向吞吐和 38 B 请求取最近整数。短突发每秒提交一次 32 条背靠背请求，在各采分秒内按 `[0, 100, 350, 575, 820]` ms 循环切换偏移。截止后持续接收 2 s，再以 250 ms 间隔发送 3 条恢复请求，并持续接收到恢复窗结束。这一轮从负载开始到恢复结束期间不复位。

```sh
make -s uart-stress PORT="$port" LOAD=25 STRESS_SECONDS=3 > smoke.csv 2> smoke.log
for trial in 1 2 3; do
    for load in idle 25 60 90 burst; do
        make -s uart-stress PORT="$port" LOAD="$load" > "$load-$trial.csv" 2> "$load-$trial.log"
    done
done
```

请求为 `echo <8 位序号><24 B 固定文本>\n`，共 38 B。响应共 37 B，含 `OK ` 和 CRLF。逐字节匹配，并按请求序号关联。以写入开始至整行收到的 1 s 为超时分界。迟到是超时后在观察窗收到的正确回复，缺失是截止时仍无正确回复。错包、重复、乱序另计，能识别序号的错包与原请求并存。记录计划提交、写调用起止、实际接受字节数、首字节和整行时间。主机未写满的请求保留为主机失败。已写入字节是主机 TTY 接受量，物理线上的送达时刻仍取决于驱动和 UART 排队。macOS 的提交计时使用低合并的 kqueue 单次定时器。

窗口统一采用左闭右开。CLI 成功吞吐分别报告截止前收到的速率，以及纳入负载结束后按时返回的速率；分母均为采分窗长度。A/B 在采分窗内以整行时间对相邻、序号连续的同路节拍计算 `实际间隔 − 标称周期`，报告绝对误差 p95 与最大值、带符号偏差峰峰值、缺口和任意相邻节拍的最长间隔。名义截止期落窗的序号分别检查是否缺失或在窗外收到。恢复窗要求三条 CLI 回复按时，预期的 A/B 节拍均在窗内收到。一次主机读取中的字节共享时间戳，主机和 USB 调度以及 UART 排队共同影响时延和节拍。25% 档要求零超时、零错包和零漏拍，其余档记录负载退化和恢复。

CSV 的 `meta` 行保存计分窗、恢复起点及观察截止，`read` 行保存每批到达时间和原始字节，`request`、`response` 与 `beat` 行保存解析结果。时间统一为从本轮请求释放 EN 起算的纳秒。串口复测、汇总与样本见 [并发压测记录](benchmarks/uart-cli-periodic.md)。

### 4 MiB C2 复测

用同一份源码、Clang/LLD 13.0.1 和固定 ARM64 容器构建。首次烧录 ESP8684-DevKitC-02 前确认 ROM 芯片 ID 与 Flash 容量。官方与两份独立镜像的应用波特率为 74880 8N1，下载使用 115200。25%、60%、90% 分别计划 49、118、177 条/s。短突发仍为每秒一组 32 条，继续使用相同的相位、采分窗、观察窗和恢复校验。

```sh
make BOARD=esp8684-devkitc-02 FLASH_SIZE_MIB=4 CONCURRENT=1
make -C kernel BOARD=esp8684-devkitc-02 FLASH_SIZE_MIB=4 SAMPLE=concurrent
(cd comparators/esp-idf && ./idf.sh build --target esp32c2 concurrent && ./idf.sh build --target esp32c2 concurrent-diag)
make test-cli BOARD=esp8684-devkitc-02
make -s uart-stress BOARD=esp8684-devkitc-02 PORT="$port" LOAD=25 STRESS_SECONDS=3 > smoke.csv 2> smoke.log
```

裸机和内核分别从 `build/esp8684-devkitc-02/bare/concurrent/4mib` 和 `build/esp8684-devkitc-02/kernel/concurrent/4mib` 取镜像，烧录命令加 `BOARD=esp8684-devkitc-02 FLASH_SIZE_MIB=4`。ESP-IDF 从 `comparators/esp-idf/build/esp32c2/concurrent` 用 `esptool --chip esp32c2 --port "$port" --baud 115200 write-flash @flash_args` 烧录。正式档循环沿用上文，每个 `make uart-stress` 加 `BOARD=esp8684-devkitc-02`。 [两板复测结果](benchmarks/uart-cli-periodic.md)
