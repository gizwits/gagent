"""Boot the C3 flash-mapped image from ROM and check the UART trace."""

import argparse
import os
from pathlib import Path
import select
import subprocess
import tempfile
import time


EXPECTED = (
    b"BLE boot probe: XIP, DROM, data and BSS ready",
    b"BLE boot probe: interrupt delivered and kernel task woke",
)
FLASH_SIZE = 4 * 1024 * 1024


def expect_trace(process):
    pending = b""
    found = []
    deadline = time.monotonic() + 10
    while (remaining := deadline - time.monotonic()) > 0:
        if not select.select([process.stdout], [], [], remaining)[0]:
            break
        data = os.read(process.stdout.fileno(), 4096)
        if not data:
            break
        *lines, pending = (pending + data).split(b"\n")
        for raw in lines:
            line = raw.rstrip(b"\r")
            print(line.decode("ascii", errors="replace"), flush=True)
            if line.startswith(b"BLE boot probe:"):
                found.append(line)
                if tuple(found) != EXPECTED[:len(found)]:
                    raise RuntimeError("Unexpected boot probe trace")
                if len(found) == len(EXPECTED):
                    return
    raise RuntimeError("QEMU did not emit the complete boot probe trace")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("qemu")
    parser.add_argument("image", type=Path)
    args = parser.parse_args()

    try:
        image = args.image.read_bytes()
        if not 0 < len(image) <= FLASH_SIZE:
            raise ValueError("Expected an ESP32-C3 image of at most 4 MiB")
        with tempfile.TemporaryDirectory(prefix="gagent-ble-boot-") as directory:
            flash = Path(directory) / "flash.bin"
            flash.write_bytes(image.ljust(FLASH_SIZE, b"\xff"))
            drive = str(flash).replace(",", ",,")
            command = [args.qemu, "-M", "esp32c3", "-nographic", "-serial", "mon:stdio",
                       "-drive", f"file={drive},if=mtd,format=raw"]
            with subprocess.Popen(command, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                                  stderr=subprocess.STDOUT) as process:
                try:
                    expect_trace(process)
                finally:
                    if process.poll() is None:
                        process.terminate()
                        try:
                            process.wait(timeout=1)
                        except subprocess.TimeoutExpired:
                            process.kill()
    except (OSError, RuntimeError, ValueError) as error:
        parser.exit(1, f"{error}\n")


if __name__ == "__main__":
    main()
