# GAgent 文档索引

先从 [仓库约定](../AGENTS.md) 了解项目边界，再按当前任务打开对应文档。

| 任务 | 读哪里 |
| --- | --- |
| 构建、烧录和接线 | [项目 README](../README.md) |
| 实现或验收首轮裸机、IDF 对照和自研 OS | [首轮共同契约](phase-1.md) |
| 移植新芯片或增加开发板 | [多芯片与板卡配置](targets.md) |
| 移植 ESP32-C2 无线负载 | [C2 无线移植检查](targets.md#c2-无线移植检查) |
| 构建或复测自研 OS 和 ESP-IDF | [内核说明](../kernel/README.md) · [ESP-IDF 固定容器](../comparators/esp-idf/README.md) |
| 查看测量结果、复测或核对现有 I²C 验证状态 | [基准对比索引](benchmarks.md) |
| 构建、交互或验收 UART CLI 与双周期并发负载 | [UART CLI](uart-cli.md) |
| 构建、验收与比较 C3、4 MiB C2 的 NimBLE GATT Server | [BLE 构建与实板验收](../kernel/ble/README.md) · [自研内核与 ESP-IDF 对比](benchmarks/nimble-gatt.md) |
| 构建、复测和比较 C3 Wi-Fi Station | [自研 Station](../kernel/README.md#c3-wi-fi-station) · [ESP-IDF 对照](../comparators/esp-idf/README.md#wi-fi-station) · [热点 DNS 基准](benchmarks/wifi-station.md) |
| 构建、验收和比较 C3 Wi-Fi SoftAP | [自研 SoftAP 与实板验收](../kernel/README.md#c3-wi-fi-softap) · [ESP-IDF 对照](../comparators/esp-idf/README.md#wi-fi-softap) · [SoftAP 基准](benchmarks/wifi-softap.md) |
| 构建和验收 C3 SoftAP／BLE Wi-Fi 配网 | [自研双入口与同板验收](../kernel/provision/README.md) · [ESP-IDF 对照](../comparators/esp-idf/README.md#c3-wi-fi-配网) · [固定 iPhone 客户端](../tools/ios-provision/README.md) |
| 构建、复测和比较 4 MiB C2 Wi-Fi Station | [自研 Station](../kernel/README.md#c2-wi-fi-station) · [ESP-IDF 对照](../comparators/esp-idf/README.md#wi-fi-station) · [热点 DNS 基准与移植记录](benchmarks/wifi-c2.md) |
| 构建、验收和比较 4 MiB C2 Wi-Fi SoftAP | [自研 SoftAP 与 iPhone 验收](../kernel/README.md#c2-wi-fi-softap) · [ESP-IDF 对照](../comparators/esp-idf/README.md#wi-fi-softap) · [SoftAP 基准](benchmarks/wifi-softap.md) |

Hello World 和双周期均有裸机、自研内核和 ESP-IDF 三路实板结果。 [Hello World 对比](benchmarks/hello.md) · [双周期对比](benchmarks/periodic.md)

I²C 实板验收等从机、上拉和波形采样设备就绪后单独进行。BLE 样例在自研内核上运行固定版本的 NimBLE Host，使用获准的 Controller 和 PHY／基带库。 [无线依赖边界](../kernel/ble/README.md#源码与链接输入)

## ESP-IDF 源码参考

裸机示例无需安装 ESP-IDF。芯片定义、驱动和官方示例可查阅 [ESP-IDF v6.0.1 源码](https://github.com/espressif/esp-idf/tree/v6.0.1)。[ESP-IDF 对照构建](../comparators/esp-idf/README.md)使用固定版本的容器镜像。

构建自研内核的 BLE、Wi-Fi 或配网示例时，使用包含所需子模块的 ESP-IDF v6.0.1 源码（提交 `8c19b156084a0753687347cca1f5355782893533`）。默认目录为 `~/.espressif/v6.0.1/esp-idf`。源码位于其他目录时，在相应的 `make` 命令中指定 `IDF_SOURCE=/path/to/esp-idf-v6.0.1`。

[BLE 构建输入](../kernel/ble/README.md#源码与链接输入) · [Wi-Fi 构建输入](../kernel/README.md#链接边界) · [配网构建输入](../kernel/provision/README.md#链接输入)
