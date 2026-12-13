"""Report flash layout and linked static RAM for a built ESP-IDF comparator."""

import argparse
import csv
import json
from pathlib import Path


SECTOR_BYTES = 4096
MAIN_SRAM = {"DRAM", "IRAM", "DIRAM"}
RAM = MAIN_SRAM | {"RTC SLOW", "RTC FAST"}


def load_json(path):
    return json.loads(path.read_text(encoding="utf-8"))


def byte_range(start, end):
    return f"`[0x{start:06x}, 0x{end:06x})`"


def csv_size(value):
    if value.endswith("K"):
        return int(value[:-1]) * 1024
    if value.endswith("M"):
        return int(value[:-1]) * 1024 * 1024
    return int(value, 0)


def flash_layout(build, arguments):
    rows = []
    total_bytes = 0
    sectors = set()
    files = sorted(
        (int(address, 0), name)
        for address, name in arguments["flash_files"].items()
    )
    for offset, name in files:
        size = (build / name).stat().st_size
        if not size or size % 4 or offset % SECTOR_BYTES:
            raise ValueError(f"Unexpected size or flash alignment for {name}")
        end = offset + size
        first_sector = offset // SECTOR_BYTES
        end_sector = (end + SECTOR_BYTES - 1) // SECTOR_BYTES
        sectors.update(range(first_sector, end_sector))
        total_bytes += size
        erase = byte_range(first_sector * SECTOR_BYTES, end_sector * SECTOR_BYTES)
        rows.append(
            f"| `{name}` | {size} | {byte_range(offset, end)} | "
            f"{erase} | {end_sector - first_sector} |"
        )
    return rows, total_bytes, len(sectors)


def partition_rows(path, arguments):
    with path.open(encoding="utf-8", newline="") as source:
        rows = csv.reader(line for line in source if not line.lstrip().startswith("#"))
        partitions = [
            (name, f"{kind}/{subtype}", int(offset, 0), csv_size(size))
            for name, kind, subtype, offset, size, _ in rows
        ]
    bootloader_offset = int(arguments["bootloader"]["offset"], 0)
    table_offset = int(arguments["partition-table"]["offset"], 0)
    reservations = [
        ("bootloader", "镜像预留", bootloader_offset, table_offset - bootloader_offset),
        ("partition-table", "表预留", table_offset, SECTOR_BYTES),
        *partitions,
    ]
    return [
        f"| `{name}` | {kind} | {byte_range(start, start + size)} | {size} |"
        for name, kind, start, size in reservations
    ]


def static_ram_rows(size_report):
    regions = [region for region in size_report["layout"] if region["name"] in RAM]
    rows = []
    for region in regions:
        for name, section in region["parts"].items():
            rows.append(f"| {region['name']} | `{name}` | {section['size']} |")
        rows.append(f"| {region['name']} | **合计** | **{region['used']}** |")
    main_regions = [region for region in regions if region["name"] in MAIN_SRAM]
    used = sum(region["used"] for region in main_regions)
    capacity = sum(region["total"] for region in main_regions)
    return rows, used, capacity


def report(build):
    project = load_json(build / "project_description.json")
    if project["target"] not in {"esp32c2", "esp32c3"}:
        raise ValueError("Expected an ESP32-C2 or ESP32-C3 build")
    arguments = load_json(build / "flasher_args.json")
    if any(
        entry.get("encrypted") not in (None, False, "false")
        for entry in arguments.values()
        if isinstance(entry, dict)
    ):
        raise ValueError("Expected unencrypted flash images")
    size_report = load_json(build / "size.json")
    elf = Path(project["app_elf"]).name
    app = arguments["app"]["file"]
    flash_rows, flash_bytes, sectors = flash_layout(build, arguments)
    reservations = partition_rows(build / "partitions.csv", arguments)
    ram_rows, main_sram, capacity = static_ram_rows(size_report)

    return "\n".join([
        "## 镜像与烧录范围",
        "",
        f"应用 ELF `{elf}` 为 {(build / elf).stat().st_size} B。",
        f"应用镜像 `{app}` 为 {(build / app).stat().st_size} B。",
        f"烧录文件合计 {flash_bytes} B，覆盖 {sectors} 个 4 KiB 擦除扇区",
        f"（{sectors * SECTOR_BYTES} B）。地址范围含起点，尾地址为开区间。",
        "",
        "| 烧录文件 | 字节 | 数据写入范围 | 擦除范围 | 4 KiB 扇区数 |",
        "| --- | ---: | --- | --- | ---: |",
        *flash_rows,
        "",
        "## Flash 预留空间",
        "",
        "| 区域 | 类型 | 地址范围 | 预留字节 |",
        "| --- | --- | --- | ---: |",
        *reservations,
        "",
        "## 链接静态 RAM",
        "",
        f"主 SRAM 链接范围 {capacity} B，静态占用 {main_sram} B，余量 {capacity - main_sram} B。",
        "统计取自 `esp_idf_size` 的 DRAM、IRAM 和 DIRAM。启动后的栈、堆和保留区需单独测量。",
        "",
        "| 链接区域 | 段 | 字节 |",
        "| --- | --- | ---: |",
        *ram_rows,
    ])


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("build_dir", type=Path, help="IDF build dir with size.json and partitions.csv")
    args = parser.parse_args()
    try:
        print(report(args.build_dir))
    except (OSError, KeyError, ValueError) as error:
        parser.error(str(error))


if __name__ == "__main__":
    main()
