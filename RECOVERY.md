# GAgent 基准数据与版本对照

[基准对比索引](docs/benchmarks.md)汇总各项实验的测量结果。[提交对照表](docs/recovery/commits.tsv)可用于核对实测记录引用的开发版本。表中的提交属于实验期间的开发历史，公开仓库不包含这些 Git 对象。

[文件清单](docs/recovery/files.tsv)记录了归档时的文件状态与 SHA-256。清单中的摘要仅适用于相应快照。两份缺失的压缩包仅保留原始摘要。

## 样本完整性

下表列出缺少完整原始文件的实验。[实测片段](docs/recovery/partial/)中的空白字段表示未知。片段可用于核对单条观测值，无法据此复算整组统计量或验证完整性。

| 原记录 | 可用数据 |
| --- | --- |
| `comparators/esp-idf/qemu-smoke.log` | [固定容器应用输出](docs/recovery/partial/qemu-smoke.log) 及 [早期运行摘录](docs/recovery/partial/early/qemu-smoke-excerpts.txt)。终版原 Git blob 为 `852c5f55dbc569c652ec8d9f4038f122ec591405`。 |
| `docs/data/c{2,3}-cli-uart.csv` | C2 有 674/702 条，C3 有 61/702 条。两份验证摘要均在 `docs/data/`。 |
| `docs/data/c{2,3}-uart-stress-build.sha256` | 各保留 19/20 项。两个文件均缺一项 SDK 配置摘要。 |
| `docs/data/c{2,3}-uart-stress-samples.tar.gz` | 保留原始压缩包的 SHA-256 和验证记录。 |
| `docs/data/nimble-first-adv.csv` | 仅表头，汇总见 [NimBLE 对比](docs/benchmarks/nimble-gatt.md)。 |
| `docs/data/c2-wifi-*.csv` | DNS 试跑、内存、时序分别有 10/38、2/9、2/30 条完整样本，另有部分字段。正式时序保留 20 条的 18/35 列，内存保留 6 条的 24/35 列。 |
| `docs/data/c3-wifi-*.csv` 中的 5 份记录 | DNS 时序保留 3/20 条，另有部分时间间隔。快速 ARP 试跑和时序、WPA SHA 时序、稳定性时序均只有部分字段。DNS 内存表完整。 |

C2 PTI 诊断报告中的两处固定 ESP-ROM 启动标识根据同一轮测试同一块板前两次启动的原文补全。其余可读实测值来自记录。早期 C2 CLI 构建校验表保留 6/8 项，位于 [早期片段目录](docs/recovery/partial/early/)，终版 8 项齐全。

## 离线复核范围

- 使用原版依赖锁定信息离线执行 Rust 测试，主线 29 项通过。C2 与 C3 的 CLI 主机测试、I²C、双周期、配网状态机和配网协议编解码测试均通过。
- 使用 Clang/LLD 13.0.1、`MARCH=rv32imc`，构建了裸机及自研内核的 28 个镜像。20 个镜像的 SHA-256 可在历史输出中找到。独立 UART CLI 的原始校验表对应并发负载合入前的版本，按该版本另行构建的 4 个镜像全部匹配。
- `comparators/esp-idf/diagnostic-probes.patch` 对应较早的 BLE 和 Wi-Fi 源码，应用补丁前需核对上下文。
- 离线复核未覆盖无线固件、ESP-IDF 容器、完整 iOS 构建和实板验收。实板结论来自各项实验的测量记录。
