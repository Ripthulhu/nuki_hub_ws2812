"""Check the OTA slot limits and identify the matching two-image build."""

import argparse
import csv
import hashlib
import json
from pathlib import Path
import re


def write_manifest(release, revision, partition_file):
    if not re.fullmatch(r"[0-9a-f]{40}|[0-9a-f]{64}", revision):
        raise ValueError("Expected a full Git revision")
    rows = csv.reader(line for line in partition_file.read_text().splitlines()
                      if line.strip() and not line.lstrip().startswith("#"))
    slots = {row[2].strip(): int(row[4].strip(), 0) for row in rows if row[1].strip() == "app"}
    images = {}
    for slot, name in (("ota_0", "nuki_hub_esp32s3oct.bin"),
                       ("ota_1", "nuki_hub_updater_esp32s3oct.bin")):
        path = release / name
        contents = path.read_bytes()
        free = slots[slot] - len(contents)
        if not contents or free < 0:
            raise ValueError(f"Invalid OTA image size: {path}")
        images[name] = {"slot": slot, "bytes": len(contents), "free_bytes": free,
                        "sha256": hashlib.sha256(contents).hexdigest()}
        print(f"{name}: {len(contents)} bytes, {free} bytes free in {slot}")
    result = {"git_revision": revision, "images": images}
    (release / "ota-manifest.json").write_text(json.dumps(result, indent=2) + "\n", encoding="utf-8")
    return result


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("release", type=Path)
    parser.add_argument("revision")
    args = parser.parse_args()
    write_manifest(args.release, args.revision, Path(__file__).resolve().parents[1] / "partitions.csv")
