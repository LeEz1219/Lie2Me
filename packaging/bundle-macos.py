#!/usr/bin/env python3
"""Finish the macOS development bundle after macdeployqt."""

import argparse
import os
from pathlib import Path
import re
import shutil
import subprocess


SYSTEM = ("/usr/lib/", "/System/Library/", "/Library/Apple/System/Library/")


def inspect(image):
    def otool(flag):
        return subprocess.check_output(["otool", "-arch", "arm64", flag, image], text=True)

    # Paths can contain spaces. The dylib's own install name precedes its dependencies.
    deps = re.findall(r"^\s+(.+?) \(compatibility version ", otool("-L"), re.MULTILINE)
    commands = otool("-l")
    identity = deps.pop(0) if "cmd LC_ID_DYLIB" in commands else None
    rpaths = re.findall(r"^\s+path (.+?) \(offset \d+\)", commands, re.MULTILINE)
    return identity, [ref for ref in deps if not ref.startswith(SYSTEM)], rpaths


def bundle(app):
    contents = app / "Contents"
    executables = contents / "MacOS"
    frameworks = contents / "Frameworks"
    main = executables / "Lie2Me"
    pending = [(image, image) for image in (main, executables / "ffmpeg")]
    for path in (main, executables / "ffmpeg", frameworks):
        if not path.resolve(strict=True).is_relative_to(app):
            raise RuntimeError(f"Expected a local bundle file at {path}")
    visited = set()
    copied = {}

    def expand(path, origin):
        return Path(path.replace("@loader_path", str(origin.parent)).replace("@executable_path", str(executables)))

    def resolve(ref, origin, rpaths):
        if ref.startswith("@rpath/"):
            suffix = ref.removeprefix("@rpath/")
            candidates = [frameworks / suffix, *(expand(base, origin) / suffix for base in rpaths)]
        else:
            candidates = [expand(ref, origin)]
        for candidate in candidates:
            if candidate.is_absolute() and candidate.is_file():
                return candidate.resolve()
        raise RuntimeError(f"Cannot resolve {ref} required by {origin}")

    # Examine the original path when resolving a copied library's @loader_path.
    # Each install name gets one destination, including in cyclic dependency graphs.
    while pending:
        image, origin = pending.pop()
        if image in visited:
            continue
        visited.add(image)
        identity, deps, rpaths = inspect(image)
        changes = []
        if identity and not identity.startswith("@rpath/"):
            changes += ["-id", "@rpath/" + image.name]
        for base in rpaths:
            if base.startswith("/") and not base.startswith(SYSTEM):
                changes += ["-delete_rpath", base]
        for ref in deps:
            source = resolve(ref, origin, rpaths)
            target = source
            if not source.is_relative_to(contents):
                if source.suffix != ".dylib":
                    raise RuntimeError(f"External framework or unsupported library {source} required by {image}")
                target = frameworks / source.name
                if target not in copied:
                    if target.exists():
                        raise RuntimeError(f"Library name conflict between {source} and {target}")
                    shutil.copy(source, target)
                    copied[target] = source
                elif copied[target] != source:
                    raise RuntimeError(f"Library name conflict between {source} and {copied[target]}")
            if target != source or ref.startswith("/") or (ref.startswith("@rpath/") and
                                                           (image in copied or image.name == "ffmpeg")):
                portable = "@loader_path/" + os.path.relpath(target, image.parent)
                if ref != portable:
                    changes += ["-change", ref, portable]
            # Qt manages the internal layout and signatures of its own frameworks.
            if target.suffix == ".dylib":
                pending.append((target, copied.get(target, source)))
        if changes or image in copied:
            image.chmod(image.stat().st_mode | 0o200)
        if changes:
            subprocess.run(["install_name_tool", *changes, image], check=True)
        if image != main and (changes or image in copied or image.parent == executables):
            subprocess.run(["codesign", "--force", "--sign", "-", image], check=True)

    for image in visited:
        _, deps, rpaths = inspect(image)
        for ref in deps:
            if ref.startswith("/") or not resolve(ref, image, rpaths).is_relative_to(contents):
                raise RuntimeError(f"Unbundled dependency {ref} in {image}")
    subprocess.run(["codesign", "--force", "--sign", "-", app], check=True)
    print(f"Checked {len(visited)} arm64 binaries and bundled {len(copied)} additional libraries.")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("app", type=Path)
    bundle(parser.parse_args().app.resolve(strict=True))
