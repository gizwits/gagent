"""Exercise the common UART CLI suite against an ESP32-C3 QEMU image."""

import argparse
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import time


def flash_image(path):
    flash = bytearray(b"\xff" * (4 * 1024 * 1024))
    if path.is_dir():
        files = json.loads((path / "flasher_args.json").read_text())["flash_files"]
        sources = [(int(offset, 0), path / name) for offset, name in files.items()]
    else:
        sources = [(0, path)]
    for offset, name in sources:
        data = name.read_bytes()
        if not 0 <= offset < offset + len(data) <= len(flash):
            raise ValueError(f"Invalid Flash range for {name}")
        flash[offset:offset + len(data)] = data
    return flash


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--qemu", default="qemu-system-riscv32")
    parser.add_argument("--tool", default="build/host-tools/release/c3tool")
    parser.add_argument("--concurrent", action="store_true", help="allow numbered beats in the CLI suite")
    parser.add_argument("--stress", choices=["idle", "25", "60", "90", "burst"],
                        help="run a short concurrent capture instead of the CLI suite")
    parser.add_argument("--seconds", type=int, default=3, help="stress window length")
    parser.add_argument("image", type=Path, help="ROM binary or ESP-IDF build directory")
    args = parser.parse_args()

    try:
        # Use a short path for platforms with a small sockaddr_un.sun_path.
        with tempfile.TemporaryDirectory(prefix="gagent-cli-", dir="/tmp") as temp:
            flash = Path(temp) / "flash.bin"
            flash.write_bytes(flash_image(args.image))
            uart = Path(temp) / "uart"
            command = [args.qemu, "-M", "esp32c3", "-display", "none", "-monitor", "none",
                       "-serial", f"unix:{uart},server=on,wait=on",
                       "-drive", f"file={flash},if=mtd,format=raw"]
            with subprocess.Popen(command, stdin=subprocess.DEVNULL, stdout=sys.stderr) as qemu:
                try:
                    deadline = time.monotonic() + 5
                    while not uart.exists():
                        if qemu.poll() is not None or time.monotonic() >= deadline:
                            raise RuntimeError("QEMU did not open its simulated UART socket")
                        time.sleep(0.02)
                    if args.stress:
                        tool = [args.tool, "uart-stress", "--load", args.stress, "--seconds",
                                str(args.seconds), "--socket", uart]
                        timeout = args.seconds + 15
                    else:
                        tool = [args.tool, "cli-check", "--board", "esp32-c3-devkitc-02u",
                                "--socket", uart]
                        if args.concurrent:
                            tool.append("--concurrent")
                        timeout = 20
                    subprocess.run(tool, check=True, timeout=timeout)
                finally:
                    if qemu.poll() is None:
                        qemu.terminate()
                        try:
                            qemu.wait(timeout=1)
                        except subprocess.TimeoutExpired:
                            qemu.kill()
    except (OSError, ValueError, RuntimeError, subprocess.SubprocessError) as error:
        parser.exit(1, f"{error}\n")


if __name__ == "__main__":
    main()
