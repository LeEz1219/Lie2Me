#!/usr/bin/env python3
"""Copy only matching baseline assets from an existing local installation."""

import argparse
import csv
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
from tempfile import NamedTemporaryFile

ROOT = Path(__file__).resolve().parents[1]


def matches(path, size, digest):
    if path.is_symlink() or not path.is_file() or path.stat().st_size != size:
        return False
    checksum = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            checksum.update(block)
    return checksum.hexdigest() == digest


def collect(profile, output, include_lips):
    receipt = profile / "models.json"
    tracks = json.loads(receipt.read_text(encoding="utf-8")) if receipt.is_file() else {}
    with (ROOT / "models.tsv").open(encoding="utf-8", newline="") as handle:
        assets = list(csv.reader(handle, delimiter="\t"))
    if len(assets) != 15:
        raise ValueError("Incomplete model catalogue")
    pending = []
    for group, name, length, digest, _ in assets:
        if group == "lips" and not include_lips:
            continue
        if not re.fullmatch(r"(?:[a-zA-Z0-9_-]+/)?[a-zA-Z0-9_-][a-zA-Z0-9_.-]*", name):
            raise ValueError("Invalid asset name")
        size = int(length)
        target = output / name
        if target.parent.is_symlink() or target.is_symlink():
            raise ValueError(f"Refusing to write through a link at {target}")
        if target.exists():
            if not matches(target, size, digest):
                raise ValueError(f"Existing file differs from the baseline. Left it unchanged at {target}")
            continue
        pack = tracks.get(group, {}).get("folder", "")
        if not isinstance(pack, str) or not re.fullmatch("[0-9a-f]{32}", pack):
            raise ValueError(f"Missing {name}. Install the {group} model in Model setup first.")
        base = profile / "model-packs" / pack
        source = base / name
        if (base.parent.is_symlink() or base.is_symlink() or source.parent.is_symlink()
                or not matches(source, size, digest)):
            raise ValueError(f"{name} is missing or differs from the pinned baseline. Check the profile and revision.")
        pending.append((source, target, size, digest))
    for source, target, size, digest in pending:
        target.parent.mkdir(parents=True, exist_ok=True)
        temp = NamedTemporaryFile(dir=target.parent, delete=False)
        try:
            with temp, source.open("rb") as stream:
                shutil.copyfileobj(stream, temp, 1024 * 1024)
            if not matches(Path(temp.name), size, digest):
                raise ValueError(f"Copy verification failed for {target.name}")
            os.link(temp.name, target)
            print("Copied", target.relative_to(output))
        finally:
            Path(temp.name).unlink(missing_ok=True)
    print("Verified", sum(group != "lips" or include_lips for group, *_ in assets), "model files in", output)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--profile", type=Path, default=Path(os.environ.get("LIE2ME_HOME") or Path.home() / "Lie2Me"))
    parser.add_argument("--include-lips", action="store_true", help="Include visual speech for non-commercial research")
    args = parser.parse_args()
    try:
        collect(args.profile, ROOT / "models", args.include_lips)
    except (OSError, ValueError, AttributeError) as error:
        parser.exit(1, f"Could not prepare models. {error}\n")
