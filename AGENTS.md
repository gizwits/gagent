# GAgent 仓库约定

- 从[文档索引](docs/README.md)按任务查阅资料。默认开发板为 ESP32-C3-DevKitC-02U，ESP8684-DevKitC-02（C2）使用 `BOARD=esp8684-devkitc-02`。各板的芯片、Flash 和串口配置见[板卡说明](docs/targets.md)。
- 裸机在 `firmware/`，Rust 主机工具在 `tools/`，自研内核在 `kernel/`，独立的 ESP-IDF 对照在 `comparators/esp-idf/`。裸机和自研内核使用独立的 C 与 RISC-V 启动代码。BLE 和 Wi-Fi 示例的依赖见 [ESP-IDF 源码参考](docs/README.md#esp-idf-源码参考)。
- `make` 构建裸机，`make run` 烧录并监视，`make monitor` 仅接收串口，`make timing` 采集启动与输出时序。用 `make ports` 查看串口，多个串口时用 `PORT=...` 指定目标。烧录前确认开发板和串口未被占用。接线见 [README](README.md)。
- 同功能对照优先比较固件大小与可用 RAM，并记录自研内核相对裸机的增量。诊断构建单独记录开销，数据附构建配置和证据。[首轮验收标准](docs/phase-1.md) · [基准对比索引](docs/benchmarks.md)
