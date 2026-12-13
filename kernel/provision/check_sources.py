"""Verify the additional pinned C3 provisioning inputs."""

import argparse
import hashlib
from pathlib import Path
import subprocess
import sys

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("source", type=Path)
parser.add_argument("--crypto-only", action="store_true")
args = parser.parse_args()
idf = args.source
inputs = {
    "components/mbedtls/mbedtls": "582ff482038db6e4010dbf6f943d97b05ad06ea5",
}
if not args.crypto_only:
    inputs["components/esp_coex/lib"] = "28761900446e46452e252c46092f54ec52fb4707"
for path, expected in inputs.items():
    directory = idf / path
    git = ["git", "-C", directory]
    revision = subprocess.check_output([*git, "rev-parse", "HEAD"], text=True).strip()
    if revision != expected:
        sys.exit(f"{directory}: expected {expected}, found {revision}")
    if subprocess.run([*git, "diff", "--quiet", "HEAD", "--"], check=False).returncode:
        sys.exit(f"{directory}: tracked files differ from the pinned revision")

if not args.crypto_only:
    archive = idf / "components/esp_coex/lib/esp32c3/libcoexist.a"
    expected = "b7db800eb60d1bf3fb07a5d786b9780090554b4fba3e3069d38e55a8fede0d18"
    actual = hashlib.sha256(archive.read_bytes()).hexdigest()
    if actual != expected:
        sys.exit(f"{archive}: expected SHA-256 {expected}, found {actual}")
