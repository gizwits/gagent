"""Verify the BLE input revisions before linking."""

import hashlib
from pathlib import Path
import subprocess
import sys


IDF_COMMIT = "8c19b156084a0753687347cca1f5355782893533"
COMMON_SUBMODULES = {
    "esp_phy/lib": "ac744ff2c5c39c63f8cdd503d4074905647fdbb6",
    "bt/host/nimble/nimble": "7075927f97c648af650a288e94a8c80dd7f00c27",
}
CONTROLLER_SUBMODULES = {
    "esp32c2": ("bt/controller/lib_esp32c2/esp32c2-bt-lib",
                "a1e63f9079c48dbb01033f7930ba09f9336ea6ca"),
    "esp32c3": ("bt/controller/lib_esp32c3_family",
                "ebd6043a8e3c3bbde45ee483895303b9c1229ab5"),
}
LIBRARIES = {
    "esp32c2": {
        "bt/controller/lib_esp32c2/esp32c2-bt-lib/libble_app.a":
            "24c74da03aaac5eaff1250afe62f994fecf0629a4efda24f36a7c049eb93a45c",
        "esp_phy/lib/esp32c2/libphy.a":
            "57310c41de1b99bd3b186658bb78522801b4f57a3101b62abbac9667b171328a",
        "esp_phy/lib/esp32c2/libbtbb.a":
            "c8dbf57b709c16b4c1a307684da1d6e06f16adadadbd82b7b740e569227c4151",
    },
    "esp32c3": {
        "bt/controller/lib_esp32c3_family/esp32c3/libbtdm_app.a":
            "42fe4f993e31e4de8e9fb97e2486f9f937776f7640e2df082f652da378433d0b",
        "esp_phy/lib/esp32c3/libphy.a":
            "94c0e05bb4d5a79917a382496c108fff4ed96f784575550a6d931caaca104aa9",
        "esp_phy/lib/esp32c3/libbtbb.a":
            "5e950a8cf21e6eacebea617b4e36361892d93685c6dec12b9260fac4b4d59dcb",
    },
}


def check_revision(directory, revision):
    actual = subprocess.check_output(["git", "-C", directory, "rev-parse", "HEAD"], text=True)
    if actual.strip() != revision:
        raise ValueError(f"Expected {directory} at {revision}, found {actual.strip()}")


def check_worktree(directory, paths):
    result = subprocess.run(
        ["git", "-C", directory, "diff", "--quiet", "HEAD", "--", *paths], check=False
    )
    if result.returncode:
        raise ValueError(f"Cannot verify clean pinned source files in {directory}")


def main():
    if len(sys.argv) not in (2, 3):
        raise ValueError("Usage: check_sources.py IDF_SOURCE [esp32c2|esp32c3]")
    idf = Path(sys.argv[1])
    soc = sys.argv[2] if len(sys.argv) == 3 else "esp32c3"
    if soc not in LIBRARIES:
        raise ValueError(f"Unsupported BLE target {soc}")
    check_revision(idf, IDF_COMMIT)
    components = idf / "components"
    for relative_path, revision in (*COMMON_SUBMODULES.items(), CONTROLLER_SUBMODULES[soc]):
        check_revision(components / relative_path, revision)
    check_worktree(idf, [
        "components/esp_common/include", f"components/esp_phy/{soc}",
        "components/esp_phy/include", f"components/esp_rom/{soc}/ld", "components/bt/porting",
    ])
    check_worktree(components / "bt/host/nimble/nimble", ["nimble", "porting"])
    for relative_path, expected in LIBRARIES[soc].items():
        library = components / relative_path
        actual = hashlib.sha256(library.read_bytes()).hexdigest()
        if actual != expected:
            raise ValueError(f"Expected SHA-256 {expected} for {library}, found {actual}")
    print(f"ESP-IDF v6.0.1 source revisions and {soc} BLE archive digests verified")


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        sys.exit(str(error))
