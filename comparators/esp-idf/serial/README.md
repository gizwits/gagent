# OrbStack 串口

固定容器通过 OrbStack 映射的 CP2102N 识别了实板，自动复位进入下载模式并启动下载 stub。在 230400 波特读取 Flash 时实板停止响应，本轮改用 macOS 原生 esptool 5.3.dev3 按 `flash_args` 验证写入，并用 Rust 主机工具采集 UART0 时序。 [C3 Hello 实板记录](../../../docs/benchmarks/hello.md#c3) · [C3 双周期实板记录](../../../docs/benchmarks/periodic.md#c3)

## 实板复测

在 macOS 执行 `orb serial list`，识别板载 CP2102N 并取其 Linux 侧设备路径。OrbStack 会将串口转发为 Linux 字符设备。容器只需映射已选定的设备。操作期间关闭宿主机和其他容器中使用该串口的工具。 [OrbStack 串口转发](https://docs.orbstack.dev/features/usb#serial--uart-devices) · [Docker 设备映射](https://docs.docker.com/reference/cli/docker/container/run/#device)

在 `comparators/esp-idf/` 用以下命令进入固定镜像，各负载分别选择相应的构建目录。将 `/dev/CHOOSE-LINUX-UART` 换成实际的 Linux 侧设备路径。

```sh
orb serial list
orb_uart=/dev/CHOOSE-LINUX-UART
./idf.sh shell --device "$orb_uart:/dev/gagent-uart"
```

在容器交互式 shell 中运行。串口输出为 UART0、115200 8N1。退出监视用 `Ctrl+]`。测启动时，先开采集，再按统一规程复位，以保留首条就绪标记。

```sh
ls -l /dev/gagent-uart
idf.py -B build/hello -p /dev/gagent-uart flash
idf.py -B build/hello -p /dev/gagent-uart monitor --no-reset
```

如需手动进入下载模式，按住 BOOT，在按下并松开 RESET 后松开 BOOT。使用下方的 `esptool` 命令，把复位参数换成 `--before no-reset --after no-reset`。写入校验成功后按 RESET 启动。 [ESP32-C3 下载模式](https://docs.espressif.com/projects/esptool/en/latest/esp32c3/advanced-topics/boot-mode-selection.html)

## macOS 串口备用路径

使用与固定容器相同版本的 `esptool` 和 `esp-idf-monitor`。从 `comparators/esp-idf/` 用 `./idf.sh exec python -m pip show esptool esp-idf-monitor` 核对版本。用宿主机实际的 `/dev/cu.*` 路径替换示例变量。写入参数、偏移和二进制文件直接取自容器构建产物，因此从各自的构建目录调用 `esptool`。 [esptool 烧录命令](https://docs.espressif.com/projects/esptool/en/latest/esp32c3/esptool/basic-commands.html#write-binary-data-to-flash-write-flash)

```sh
mac_uart=/dev/cu.CHOOSE-MAC-UART
(
  cd build/hello || exit
  python -m esptool --chip esp32c3 --port "$mac_uart" --baud 230400 \
    --before default-reset --after hard-reset write-flash @flash_args
) &&
python -m esp_idf_monitor --target esp32c3 --port "$mac_uart" --baud 115200 \
  --no-reset --disable-address-decoding
```

## 无板复测

下面将 OrbStack Linux VM 的 PTY 分配器映射入容器，通过映射的设备打开合成串口并用 pySerial 按 115200 8N1 读回一行。后面的 dry-run 检查 IDF 烧录和监视命令的参数及任务依赖。物理 UART 的控制线和下载协议需要实板验证。

```sh
./idf.sh shell --device /dev/ptmx:/dev/gagent-test-ptmx
```

完成 Hello 构建后，在容器内运行。

```sh
python - <<'PY'
import ctypes
import os
import serial

libc = ctypes.CDLL(None, use_errno=True)
libc.ptsname.restype = ctypes.c_char_p
master = os.open("/dev/gagent-test-ptmx", os.O_RDWR | os.O_NOCTTY)
try:
    if libc.grantpt(master) != 0 or libc.unlockpt(master) != 0:
        raise OSError(ctypes.get_errno(), "failed to configure synthetic PTY")
    slave = os.fsdecode(libc.ptsname(master))
    with serial.Serial(slave, 115200, timeout=2) as uart:
        expected = b"synthetic UART\r\n"
        os.write(master, expected)
        assert uart.readline() == expected
        print(f"{slave}: received {expected!r} at {uart.baudrate} {uart.bytesize}{uart.parity}{uart.stopbits:g}")
finally:
    os.close(master)
PY
idf.py --dry-run -B build/hello -p /dev/gagent-test-ptmx flash monitor --no-reset
ninja -C build/hello -t commands flash | tail -1
```

2026-12-04 在 OrbStack 2.2.5、Docker 29.8.2 上使用 `./idf.sh` 固定的 ESP-IDF v6.0.1 arm64 镜像完成复测。容器使用宿主机 UID/GID，禁用容器网络。pySerial 3.5 从映射设备分配的 `/dev/pts/0` 收到 `b'synthetic UART\r\n'`。v6.0.1 的 `idf.py` 成功解析 dry-run 命令并加入 Flash 依赖 `all`。Ninja 列出的烧录命令从 `build/hello` 调用 esptool 5.3.dev2，使用 ESP32-C3、`default-reset`、`hard-reset` 和 `write-flash @flash_args`。

镜像中的 IDF Monitor 版本为 1.9.0。同版本在合成串口预检中即使使用 `--no-reset` 仍会设置 DTR/RTS，合成 PTY 在这一步返回 `ENOTTY`。
