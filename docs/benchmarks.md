# 基准对比索引

每格按 **裸机 · 自研内核 · ESP-IDF** 排列。C2 数据来自 4 MiB 板卡。

| 实验 | 板卡 | Flash 占用（KiB） | 启动后 RAM 占用／总量（KiB） | 启动时间中位数（ms） |
| --- | --- | ---: | ---: | ---: |
| [Hello World](benchmarks/hello.md) | C3 | 4 · 4 · 140 | 4.3/384 · 3.1/384 · 49.8/384 | 35.0 · 34.9 · 261.6 |
| [Hello World](benchmarks/hello.md) | C2 | 4 · 4 · 132 | 4.3/256 · 3.1/256 · 50.8/256 | 33.1 · 33.3 · 354.0 |
| [双周期任务](benchmarks/periodic.md) | C3 | 4 · 4 · 140 | 4.4/384 · 4.3/384 · 49.9/384 | 34.4 · 34.5 · 261.8 |
| [双周期任务](benchmarks/periodic.md) | C2 | 4 · 4 · 132 | 4.4/256 · 4.3/256 · 50.9/256 | 34.5 · 34.6 · 353.6 |
| [独立 UART CLI](benchmarks/uart-cli.md) | C3 | 4 · 4 · 156 | 5.4/384 · 4.2/384 · 52.8/384 | 34.5 · 34.4 · 270.4 |
| [独立 UART CLI](benchmarks/uart-cli.md) | C2 | 4 · 4 · 144 | 5.4/256 · 4.2/256 · 53.8/256 | 34.6 · 34.6 · 365.5 |
| [UART CLI 与双周期并发](benchmarks/uart-cli-periodic.md) | C3 | 4 · 4 · 160 | 5.8/384 · 6.8/384 · 57.0/384 | 34.5 · 34.4 · 270.5 |
| [UART CLI 与双周期并发](benchmarks/uart-cli-periodic.md) | C2 | 4 · 4 · 148 | 5.8/256 · 6.7/256 · 58.0/256 | 34.7 · 34.7 · 365.5 |
| [NimBLE GATT Server](benchmarks/nimble-gatt.md) | C3 | — · 272 · 328 | — · 67.4/384 · ≈139.7/384 | — · 248.9 · 249.1 |
| [NimBLE GATT Server](benchmarks/nimble-gatt.md) | C2 | — · 204 · 236 | — · 66.5/256 · ≈103.8/256 | — · 265.3 · 244.7 |
| [Wi-Fi Station（首轮）](benchmarks/wifi-station.md) · [快速 ARP 复测](benchmarks/wifi-station.md#快速-arp-复测) | C3 | — · 436 · 612 | — · 103.4/384 · ≈153.6/384 | — · 104.5 · 261.7 |
| [Wi-Fi Station](benchmarks/wifi-c2.md) | C2 | — · 364 · 516 | — · 100.9/256 · ≈132.1/256 | — · 85.0 · 296.8 |
| [Wi-Fi SoftAP](benchmarks/wifi-softap.md) | C3 | — · 432 · 640 | — · 105.1/384 · ≈156.1/384 | — · 550.2 · 426.7 |
| [Wi-Fi SoftAP](benchmarks/wifi-softap.md) | C2 | — · 364 · 540 | — · 102.6/256 · ≈134.6/256 | — · 448.4 · 460.3 |
| [I²C 探测](benchmarks/i2c.md) | C3 | 4 · 4 · 152 | 5.3/384 · 4.1/384 · ≥44.3/384 | — |
| [I²C 寄存器读](benchmarks/i2c.md) | C3 | 4 · 4 · 152 | 5.7/384 · 4.3/384 · ≥44.3/384 | — |

Flash 按烧录覆盖的擦除扇区计算。RAM 总量取扣除 Cache 的片上主 SRAM，不计 RTC SRAM。占用计入静态预留和独立堆的已用量。堆已计入静态预留时，只扣除其空闲量。`≈` 表示估算，`≥` 表示静态下限，`—` 表示未测或无对应实现。 [C3 数据表](https://documentation.espressif.com/esp32-c3_datasheet_en.pdf#page=34) · [C2 数据表](https://documentation.espressif.com/esp8684_datasheet_en.pdf#page=3)

启动时间从请求释放 `EN` 计起，串口实验到首个就绪输出，NimBLE 到 Mac 首次收到可连接广播，Wi-Fi Station 到驱动就绪，SoftAP 到热点、DHCP Server 和 UDP 端口就绪。 [首轮测量方法与构建校验](benchmarks/phase-1-baseline.md)

SoftAP 的自研版在两块板上均占用更少的 Flash 和空载 RAM。复位到 AP 就绪，C2 的自研版更快，C3 的 ESP-IDF 版更快。 [SoftAP 结论与样本](benchmarks/wifi-softap.md)
