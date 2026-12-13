"""Boot a phase-one ROM image and check a finite UART trace in Espressif QEMU."""

import argparse
from itertools import product
import os
from pathlib import Path
import select
import subprocess
import tempfile
import time


FLASH_SIZE = 4 * 1024 * 1024


def expected_traces(sample, address):
    if sample == "ticks":
        # Both tasks can be released at the same time. Accept either order.
        one_second = [("tick A",) * 4 + ("tick B",),
                      ("tick A",) * 3 + ("tick B", "tick A")]
        return [("ready",) + first + second for first, second in product(one_second, repeat=2)]
    if sample == "hello":
        return [("hello world",) * 3]

    # The emulator has no I2C device attached. Check that the image retries.
    outcomes = [f"I2C addr {address:#04x}: {result}" for result in ("timeout", "NACK")]
    return list(product(outcomes, repeat=3))


def is_app_line(line):
    return line in ("ready", "hello world") or line.startswith(("tick ", "I2C "))


def check_uart(stream, expected, timeout):
    deadline = time.monotonic() + timeout
    trace = ()
    arrivals = []
    pending = b""
    while (remaining := deadline - time.monotonic()) > 0:
        if not select.select([stream], [], [], remaining)[0]:
            break
        chunk = os.read(stream.fileno(), 4096)
        if not chunk:
            raise RuntimeError("QEMU exited before the expected UART trace completed")
        *lines, pending = (pending + chunk).split(b"\n")
        arrival = time.monotonic()
        for raw in lines:
            line = raw.decode("ascii", errors="replace").rstrip("\r")
            print(line, flush=True)
            if not trace and not is_app_line(line):
                continue
            trace += (line,)
            arrivals.append(arrival)
            expected = [candidate for candidate in expected if candidate[:len(trace)] == trace]
            if not expected:
                raise RuntimeError(f"Unexpected application trace: {trace!r}")
            if trace in expected:
                elapsed_ms = [round((arrival - arrivals[0]) * 1000, 1) for arrival in arrivals]
                print(f"Host UART arrivals after first application line (ms): {elapsed_ms}")
                return
    raise RuntimeError(f"Timed out waiting for the UART trace after {timeout:g} seconds")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--qemu", default="qemu-system-riscv32", help="Espressif QEMU executable")
    parser.add_argument("--sample", required=True, choices=("ticks", "hello", "i2c"))
    parser.add_argument("--address", type=lambda value: int(value, 0), default=0x76)
    parser.add_argument("--timeout", type=float, default=10)
    parser.add_argument("image", type=Path)
    args = parser.parse_args()

    try:
        image = args.image.read_bytes()
        if not 0 < len(image) <= FLASH_SIZE:
            raise ValueError("Expected a ROM image of at most 4 MiB")
        with tempfile.TemporaryDirectory(prefix="gagent-qemu-") as temp:
            flash = Path(temp) / "flash.bin"
            flash.write_bytes(image + b"\xff" * (FLASH_SIZE - len(image)))
            drive_file = str(flash).replace(",", ",,")
            command = [args.qemu, "-M", "esp32c3", "-nographic", "-serial", "mon:stdio",
                       "-drive", f"file={drive_file},if=mtd,format=raw"]
            with subprocess.Popen(command, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                                  stderr=subprocess.STDOUT) as qemu:
                try:
                    check_uart(qemu.stdout, expected_traces(args.sample, args.address), args.timeout)
                finally:
                    if qemu.poll() is None:
                        qemu.terminate()
                        try:
                            qemu.wait(timeout=1)
                        except subprocess.TimeoutExpired:
                            qemu.kill()
    except (OSError, RuntimeError, ValueError) as error:
        parser.exit(1, f"{error}\n")


if __name__ == "__main__":
    main()
