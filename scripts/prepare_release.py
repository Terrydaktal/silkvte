#!/usr/bin/env python3
# SPDX-License-Identifier: LGPL-3.0-or-later
"""Export numbered SilkVTE sources and optionally an Arch build directory."""

import argparse
import gzip
import hashlib
import io
import json
from pathlib import Path
import re
import shutil
import subprocess
import tarfile
import tempfile
from urllib.request import urlopen

from fork_version import ROOT, git, provenance, public_version, source

FAST_FLOAT = "https://codeload.github.com/fastfloat/fast_float/tar.gz/refs/tags/v8.1.0"
FAST_FLOAT_SHA256 = "4bfabb5979716995090ce68dce83f88f99629bc17ae280eae79311c5340143e1"
PACKAGE = "xfce4-terminal-silkvte"


def release_identity():
    if not (ROOT / ".git").exists():
        raise ValueError("use the main Git checkout to prepare a release")
    info = source(ROOT)
    if info["dirty"] or git(ROOT, "branch", "--show-current") != "main":
        raise ValueError("prepare the release from a clean main checkout")
    number = public_version(info)
    count = int(number.rsplit(".", 1)[1])
    for tag in git(ROOT, "tag", "--list", "v0.0.*").splitlines():
        match = re.fullmatch(r"v0\.0\.([0-9]+)", tag)
        if not match or int(match[1]) < count:
            continue
        if tag != "v" + number or git(ROOT, "rev-parse", tag + "^{commit}") != info["source_commit"]:
            raise ValueError(f"v{number} would reuse or precede {tag}")
    return info


def headers(path):
    if path:
        data = path.read_bytes()
    else:
        with urlopen(FAST_FLOAT, timeout=45) as response:
            data = response.read()
    if hashlib.sha256(data).hexdigest() != FAST_FLOAT_SHA256:
        raise ValueError("fast_float archive checksum mismatch")
    with tarfile.open(fileobj=io.BytesIO(data), mode="r:gz") as archive:
        for member in archive:
            name = member.name.partition("/")[2]
            if member.isfile() and name.startswith(("include/", "LICENSE-")):
                yield "subprojects/fast_float/" + name, archive.extractfile(member).read()


def export_sources(destination, info, float_path):
    revision = info["source_commit"]
    root = "silkvte-" + public_version(info)
    epoch = int(git(ROOT, "show", "-s", "--format=%ct", revision))
    # Read the committed tree. Local caches and untracked files cannot enter the archive.
    contents = subprocess.check_output([
        "git", "-C", str(ROOT), "archive", revision, "--", ".",
        ":(exclude)doc/*.mp4", ":(exclude)doc/*.webp",
    ])
    metadata = {
        "SOURCE-COMMIT": revision + "\n",
        "SOURCE-VERSION": provenance(info) + "\n",
        "SOURCE-VERSION.json": json.dumps(info, indent=2) + "\n",
    }
    with destination.open("wb") as raw, gzip.GzipFile(
        filename="", mode="wb", fileobj=raw, mtime=0
    ) as compressed, tarfile.open(fileobj=compressed, mode="w|") as output:
        def add(name, data, mode=0o644):
            member = tarfile.TarInfo(root + "/" + name)
            member.size = len(data)
            member.mode = mode
            member.mtime = epoch
            output.addfile(member, io.BytesIO(data))

        with tarfile.open(fileobj=io.BytesIO(contents)) as tree:
            for item in tree:
                if item.isdir():
                    continue
                if not item.isfile():
                    raise ValueError(f"unexpected archive member {item.name}")
                data = tree.extractfile(item).read()
                if item.name == "README.md":
                    # Keep the large comparison recordings available from the compact tree.
                    prefix = f"https://raw.githubusercontent.com/Terrydaktal/silkvte/{revision}/doc/"
                    data = re.sub(rb"\(doc/([\w.-]+\.(?:mp4|webp))(?:\?raw=true)?\)",
                                  lambda m: b"(" + prefix.encode() + m[1] + b")", data)
                add(item.name, data, 0o755 if item.mode & 0o111 else 0o644)
                if item.name == "subprojects/packagefiles/fast_float/meson.build":
                    add("subprojects/fast_float/meson.build", data)
        for name, text in metadata.items():
            add(name, text.encode())
        for name, data in headers(float_path):
            add(name, data)


def prepare_arch(directory, archive, number):
    template = ROOT / "packaging/arch"
    recipe = (template / "PKGBUILD.in").read_text()
    recipe = recipe.replace("@VERSION@", number)
    recipe = recipe.replace("@SHA256@", hashlib.sha256(archive.read_bytes()).hexdigest())
    directory.mkdir()
    (directory / "PKGBUILD").write_text(recipe)
    for filename in (PACKAGE, "private-prefix.patch"):
        shutil.copy2(template / filename, directory)
    shutil.copyfile(archive, directory / archive.name)
    metadata = subprocess.check_output(["makepkg", "--printsrcinfo"], cwd=directory)
    (directory / ".SRCINFO").write_bytes(metadata)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, default=ROOT / "dist")
    parser.add_argument("--fast-float", type=Path, help="local fast_float v8.1.0 tarball")
    parser.add_argument("--arch", action="store_true", help="also prepare the Arch package")
    args = parser.parse_args()
    info = release_identity()
    number = public_version(info)
    destination = args.output.resolve() / ("v" + number)
    if destination.exists():
        raise ValueError(f"{destination} already exists, choose another --output directory")
    destination.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=destination.parent) as scratch:
        staging = Path(scratch) / destination.name
        staging.mkdir()
        archive = staging / f"silkvte-{number}.tar.gz"
        export_sources(archive, info, args.fast_float)
        if args.arch:
            prepare_arch(staging / PACKAGE, archive, number)
        if release_identity() != info:
            raise ValueError("the checkout changed during export")
        staging.rename(destination)
    print(destination)


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, subprocess.CalledProcessError, tarfile.TarError) as error:
        raise SystemExit(f"Release preparation failed: {error}")
