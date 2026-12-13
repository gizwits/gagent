# NimBLE GATT Server

[返回基准对比索引](../benchmarks.md)

## 测试配置

C3 与 4 MiB C2 各自用同一块板比较。两版均广播该板的 `GAgents-C3` 或 `GAgents-C2`，允许一个连接，从服务 `180D` 的只读特征 `2A37` 返回 `00 48`。广播使用默认 30–60 ms 间隔，每次复位执行全量 PHY 校准。C3 为 80 MHz CPU、40 MHz DIO Flash、+9 dBm，C2 为 120 MHz CPU、30 MHz DIO Flash、0 dBm。ESP-IDF 对照保留常规 bootloader、FreeRTOS 和 WARN 日志，使用仓库固定摘要的 v6.0.1 官方 `linux/arm64` 容器。 [自研 BLE 验收](../../kernel/ble/README.md) · [ESP-IDF 构建入口](../../comparators/esp-idf/README.md)

## 结果

| 板卡 | 实现 | 烧录文件合计 B | 实际覆盖 Flash，4 KiB 扇区 | 启动后空闲堆 B | 最大空闲块 B | 复位至首次发现，中位数（最小–最大）ms | 收到／复位次数 |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: |
| C3 | 自研内核 | 276,932 | 68（278,528 B） | 18,352 | 18,336 | 248.9（88.6–602.2） | 20／20 |
| C3 | ESP-IDF | 331,856 | 82（335,872 B） | 245,784 | 114,688 | 249.1（239.6–575.9） | 20／20 |
| 4 MiB C2 | 自研内核 | 208,344 | 51（208,896 B） | 19,920 | 19,904 | 265.3（68.8–605.9） | 20／20 |
| 4 MiB C2 | ESP-IDF | 234,976 | 59（241,664 B） | 152,652 | 147,456 | 244.7（175.2–512.8） | 20／20 |

自研版在 C3 少写 54,924 B、少覆盖 14 个扇区，在 C2 少写 26,632 B、少覆盖 8 个扇区。两板当前均由 ESP-IDF 向应用提供更大的可分配堆。C3 的首次发现中位数接近。C2 本轮 ESP-IDF 的中位数低约 21 ms，两版的观测范围有重叠。

## 测量与复测

烧录文件和时延用正式镜像。Flash 按实板烧录地址计算 4 KiB 扇区并集，ESP-IDF 合计 bootloader、分区表和应用。两板的 ESP-IDF factory 分区各预留 1 MiB，表格的覆盖量按已写入的数据算。

空闲堆在首次成功启用广播约 1 秒后、无连接时由独立诊断镜像采样。自研记录固定 49,152 B 堆中的可分配负载，ESP-IDF 记录内部可按字节访问的空闲堆。自研正式镜像的链接窗口内，C3 仍有 232,944 B、C2 有 102,272 B 未交给分配器。这些空间单列，应用当前可直接分配的字节见表。诊断版沿用相同擦除扇区数。自研两板各增加 96 B 镜像和 32 B 链接 SRAM。ESP-IDF 在 C3 增加 400 B 镜像、在 C2 增加 384 B，两板各增加 8 B 链接 SRAM，采样时探针自身占用 36 B 堆。表格保留诊断版的原始读数。

### 启动后 RAM 占用复算

自研从正式镜像的链接预留扣除实测空闲堆，C3 为 87,328 − 18,352 = 68,976 B，C2 为 88,048 − 19,920 = 68,128 B。 [自研链接布局](../../kernel/ble/README.md#c3-构建与实板记录)

ESP-IDF 的占用为估算值。堆容量取链接映射中的 `_heap_start` 到同板主堆上界的长度。上界由独立 CLI 和并发诊断的 `_heap_start` 加实测堆总量交叉核对。下表用正式镜像的静态分配加诊断版的已用堆估算，占用含堆探针。 [C3 CLI 诊断](../data/c3-cli-verification.txt) · [C2 CLI 诊断](../data/c2-cli-verification.txt) · [C3 并发诊断](../data/c3-uart-stress-verification.txt) · [C2 并发诊断](../data/c2-uart-stress-verification.txt)

| 板卡 | 主堆范围（尾地址不含） | 静态分配 + 堆容量 − 空闲堆（B） | 占用估算（B） |
| --- | --- | ---: | ---: |
| C3 | `0x3fc91660`–`0x3fcdf060` | 70,875 + 317,952 − 245,784 | 143,043 |
| 4 MiB C2 | `0x3fcac610`–`0x3fcdf390` | 50,666 + 208,256 − 152,652 | 106,270 |

Mac 通过相同的 BLE 接收工具在释放 EN 前持续扫描。计时起点为串口向 EN 发出释放请求，终点为 CoreBluetooth 分发第一条匹配设备名、`180D` 且标为可连接的广播。结果包含扫描相位、USB 控制与主机回调延迟。 [计时复测](../../tools/ble-timing/README.md) · [Apple 扫描选项](https://developer.apple.com/documentation/corebluetooth/peripheral-scanning-options) · [采样字段（仅保留表头）](../recovery/partial/nimble-first-adv.csv)

## 实板验收

两份自研正式镜像与此前手机验收通过的镜像逐字节相同。两板的 ESP-IDF 对照版均经手机扫描和连接，读值 `00 48` 与同轮串口一致。 [烧录、内存和手机验收证据](../data/nimble-gatt-verification.txt)
