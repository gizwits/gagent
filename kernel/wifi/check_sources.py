import argparse
import hashlib
from pathlib import Path
import subprocess
import sys

REVISIONS = {
    ".": "8c19b156084a0753687347cca1f5355782893533",
    "components/esp_wifi/lib": "cd66d383a2634e2c7a1998a7d82c5ea41074c5af",
    "components/esp_phy/lib": "ac744ff2c5c39c63f8cdd503d4074905647fdbb6",
    "components/lwip/lwip": "fd432e4ee2cfb7f7f1c7eb7227e0173412e7b84e",
}
ARCHIVES = {
    "esp_wifi/lib/esp32c2/libcore.a": "2c1df3608c9e3ace82c5ae0fa054c96326b89e1b018224b93ab260f41b1230a0",
    "esp_wifi/lib/esp32c2/libnet80211.a": "43d7a16760e772375d886d6d9b1cb8d07a8d40f0ccd598d92c17245dc503f8d1",
    "esp_wifi/lib/esp32c2/libpp.a": "e3568979064ec0d3581f786aa42aec34c1771ee7770d32eda11c35a46061349e",
    "esp_phy/lib/esp32c2/libphy.a": "57310c41de1b99bd3b186658bb78522801b4f57a3101b62abbac9667b171328a",
    "esp_wifi/lib/esp32c3/libcore.a": "c8d7b7f0a967b13f154f643212ac7486d8fc1842cac3a6bf08a42c7be2d5326c",
    "esp_wifi/lib/esp32c3/libnet80211.a": "0af8222461aff458578e0225a0c70f7d66efad72f0e541a405aa4bd67c6b8f85",
    "esp_wifi/lib/esp32c3/libpp.a": "a801b40aa2b5aee84ccae3c67cf6c5f97e5246557399024933de7acb3c524811",
    "esp_phy/lib/esp32c3/libphy.a": "94c0e05bb4d5a79917a382496c108fff4ed96f784575550a6d931caaca104aa9",
}

parser = argparse.ArgumentParser(description="Check the pinned Wi-Fi Station inputs")
parser.add_argument("source", type=Path)
parser.add_argument("target", choices=("esp32c2", "esp32c3"))
args = parser.parse_args()
for relative, expected in REVISIONS.items():
    directory = args.source / relative
    revision = subprocess.check_output(["git", "-C", directory, "rev-parse", "HEAD"], text=True).strip()
    if revision != expected:
        sys.exit(f"{directory}: expected {expected}, found {revision}")
    if subprocess.check_output(
        ["git", "-C", directory, "status", "--porcelain", "--untracked-files=no",
         "--ignore-submodules=all"], text=True
    ):
        sys.exit(f"{directory}: tracked files differ from the pinned revision")
for relative, expected in ARCHIVES.items():
    if Path(relative).parent.name != args.target:
        continue
    archive = args.source / "components" / relative
    digest = hashlib.sha256(archive.read_bytes()).hexdigest()
    if digest != expected:
        sys.exit(f"{archive}: expected SHA-256 {expected}, found {digest}")
