#!/usr/bin/env python3
"""Stage the locked Espressif wifi_prov example and components."""

import argparse
import hashlib
import shutil
import subprocess
import tempfile
import urllib.request
import zipfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
OUTPUT = HERE.parent / "build/provisioning"
SOURCES = OUTPUT / "sources"
REGISTRY = "https://components.espressif.com/api/downloads/"
ARCHIVES = (
    (
        "wifi_prov", "1.4.0", "example", "985a26ab-febc-408a-95e5-a78d25d97148",
        "dff3c645fe02b8f5082c04bf9de189c59460d6864c3d88987e0950e439de25ab",
    ),
    (
        "network_provisioning", "1.4.0", "component", "127cbb06-1b9d-4b30-a8fa-a9af0687c14e",
        "580b92bb6d5769502d74da30cb2ca7548a487e2871a2eae431c12ff10e2ba726",
    ),
    (
        "json_generator", "2.1.0", "component", "a2108e49-9599-4b8d-b2ea-d3693a164af7",
        "19a0e9b9dab19474585bb3456f90efe358ef1c739b04f282d3f577255ba80b71",
    ),
)


def verify(path, expected):
    if not path.is_file():
        raise SystemExit(f"Missing source archive: {path}. Run ./idf.sh provisioning fetch.")
    actual = hashlib.sha256(path.read_bytes()).hexdigest()
    if actual != expected:
        raise SystemExit(f"SHA-256 mismatch: {path}: expected {expected}, found {actual}")


def fetch():
    SOURCES.mkdir(parents=True, exist_ok=True)
    for name, version, kind, object_id, digest in ARCHIVES:
        path = SOURCES / f"{name}-{version}.zip"
        if not path.exists():
            url = f"{REGISTRY}?object_id={object_id}&object_type={kind}"
            with tempfile.TemporaryDirectory(dir=SOURCES) as temporary:
                download = Path(temporary) / path.name
                with urllib.request.urlopen(url, timeout=45) as response, download.open("wb") as dest:
                    shutil.copyfileobj(response, dest)
                verify(download, digest)
                download.rename(path)
        verify(path, digest)
        print(f"{digest}  {path.name}")


def prepare():
    OUTPUT.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=OUTPUT) as temporary:
        staging = Path(temporary)
        for name, version, *_metadata, digest in ARCHIVES:
            path = SOURCES / f"{name}-{version}.zip"
            verify(path, digest)
            with zipfile.ZipFile(path) as archive:
                archive.extractall(staging)
        project = staging / "wifi_prov"
        components = project / "components"
        components.mkdir()
        for name, _version, kind, _object_id, _digest in ARCHIVES:
            if kind == "component":
                (staging / name).rename(components / name)
        subprocess.run(
            ["patch", "-p1", "-f", "-F", "0", "-i", str(HERE / "wifi-prov.patch")],
            cwd=project, check=True,
        )
        prepared = OUTPUT / "project"
        if prepared.exists():
            shutil.rmtree(prepared)
        project.rename(prepared)
        print(f"Prepared {prepared}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("action", choices=("fetch", "prepare"))
    args = parser.parse_args()
    if args.action == "fetch":
        fetch()
    else:
        prepare()
