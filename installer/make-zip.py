#!/usr/bin/env python3
#
# SPDX-FileCopyrightText: The LineageOS Project
# SPDX-License-Identifier: Apache-2.0
#
"""Makes the recovery zip of the mainline build.

make-zip.py <product out> <bootchain of device/msft/cityman> <version> <zip>

Takes super.img (sparse) and boot.img from the product directory, the LK and
the TWRP from the 3.10 device tree. Pieces of 256 MiB, each compressed on its
own: the busybox of the recovery cannot read zip files past 4 GiB.
"""
import gzip
import hashlib
import os
import re
import struct
import sys
import zipfile
from concurrent.futures import ProcessPoolExecutor

PIECE_MB = 256
SYSTEM_SIZE = 3221225472
# twrp.img of the official installer, the only recovery that gets replaced
TWRP_OLD = ("02a9c3105f50033dbb72b9948befe9be74299ee2ca1b09ea594e40ad168b9704",
            35651584)


def unsparse(path):
    """Yields the pieces of the raw image, without the empty end."""
    piece = PIECE_MB << 20
    raw = bytearray()
    with open(path, "rb") as f:
        magic, _, _, fhdr, chdr, blk, blocks, chunks, _ = struct.unpack(
            "<IHHHHIIII", f.read(28))
        assert magic == 0xED26FF3A, "super.img is not sparse"
        assert blk * blocks == SYSTEM_SIZE, "super.img has the wrong size"
        f.read(fhdr - 28)
        out, empty, done = [], 0, 0
        for _ in range(chunks):
            kind, _, count, total = struct.unpack("<HHII", f.read(12))
            f.read(chdr - 12)
            size = count * blk
            if kind == 0xCAC1:
                raw += f.read(size)
            elif kind == 0xCAC2:
                raw += f.read(4) * (size // 4)
            elif kind == 0xCAC3:
                raw += bytes(size)
            elif kind == 0xCAC4:
                f.read(4)
            else:
                raise ValueError(hex(kind))
            while len(raw) >= piece:
                out.append(bytes(raw[:piece]))
                del raw[:piece]
        if raw:
            out.append(bytes(raw))
    while out and not out[-1].strip(b"\0"):
        out.pop()
    last = len(out[-1].rstrip(b"\0"))
    out[-1] = out[-1][:(last + 4095) // 4096 * 4096]
    return out


def pack(data):
    return hashlib.sha256(data).hexdigest(), len(data), gzip.compress(data, 6, mtime=0)


def main():
    out, bootchain, version, target = sys.argv[1:5]
    here = os.path.dirname(os.path.abspath(__file__))
    read = lambda *p: open(os.path.join(*p), "rb").read()
    boot = read(out, "boot.img")
    lk = read(bootchain, "emmc_appsboot.mbn")
    twrp = read(bootchain, "twrp-cityman-a16.img")
    assert boot[:8] == twrp[:8] == b"ANDROID!"
    date = re.search(rb"next-[0-9a-f]+-(20\d{6})\0", lk).group(1).decode()
    sha = lambda b: hashlib.sha256(b).hexdigest()

    with ProcessPoolExecutor(8) as pool:
        pieces = list(pool.map(pack, unsparse(os.path.join(out, "super.img"))))
    conf = [f"VERSION='{version}'", f"SYSTEM_SIZE={SYSTEM_SIZE}",
            f"PIECE_MB={PIECE_MB}", f"PIECES={len(pieces)}",
            f"BOOT_SHA256={sha(boot)}", f"LK_SHA256={sha(lk)}", f"LK_DATE={date}",
            f"TWRP_SHA256={sha(twrp)}", f"TWRP_OLD_SHA256={TWRP_OLD[0]}",
            f"TWRP_OLD_SIZE={TWRP_OLD[1]}"]
    for i, (digest, size, _) in enumerate(pieces):
        conf += [f"PIECE_{i}={digest}", f"BYTES_{i}={size}"]

    with zipfile.ZipFile(target, "w", allowZip64=False) as z:
        def add(name, data, method=zipfile.ZIP_DEFLATED):
            info = zipfile.ZipInfo(name, (2009, 1, 1, 0, 0, 0))
            info.compress_type = method
            info.external_attr = 0o755 << 16
            z.writestr(info, data)
        base = "META-INF/com/google/android/"
        add(base + "update-binary", read(here, "update-binary"))
        add(base + "updater-script", b"# update-binary does everything\n")
        add("install.conf", "\n".join(conf) + "\n")
        add("bootchain.sh", read(here, "bootchain.sh"))
        add("boot.img", boot)
        add("emmc_appsboot.mbn", lk)
        add("twrp.img", twrp)
        for i, (_, _, data) in enumerate(pieces):
            add(f"super.{i:02d}.gz", data, zipfile.ZIP_STORED)
    print(target, os.path.getsize(target), "LK", date, len(pieces), "pieces")


if __name__ == "__main__":
    main()
