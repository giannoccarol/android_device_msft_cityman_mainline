#!/usr/bin/env python3
#
# SPDX-FileCopyrightText: The LineageOS Project
# SPDX-License-Identifier: Apache-2.0
#
"""Makes the recovery zip of the mainline build.

make-zip.py <product out> <bootchain of device/msft/cityman> <version> <zip>

Takes super.img (sparse), boot.img and system/build.prop from the product
directory, the LK and the TWRP from the 3.10 device tree. Pieces of 256 MiB,
each compressed on its own: the busybox of the recovery cannot read zip files
past 4 GiB.
"""
import gzip
import hashlib
import os
import re
import struct
import sys
import zipfile
from concurrent.futures import ThreadPoolExecutor

PIECE_MB = 256
SYSTEM_SIZE = 3221225472
# twrp.img of the official installer, the only recovery that gets replaced
TWRP_OLD = ("02a9c3105f50033dbb72b9948befe9be74299ee2ca1b09ea594e40ad168b9704",
            35651584)


def chunks_of(path):
    """Yields the raw image in blocks of at most 16 MiB."""
    step = 16 << 20
    with open(path, "rb") as f:
        magic, _, _, fhdr, chdr, blk, blocks, chunks, _ = struct.unpack(
            "<IHHHHIIII", f.read(28))
        assert magic == 0xED26FF3A, "super.img is not sparse"
        assert blk * blocks == SYSTEM_SIZE, "super.img has the wrong size"
        f.read(fhdr - 28)
        for _ in range(chunks):
            kind, _, count, _ = struct.unpack("<HHII", f.read(12))
            f.read(chdr - 12)
            size = count * blk
            fill = f.read(4) if kind in (0xCAC2, 0xCAC4) else bytes(4)
            if kind == 0xCAC4:
                continue
            assert kind in (0xCAC1, 0xCAC2, 0xCAC3), hex(kind)
            while size:
                n = min(size, step)
                yield f.read(n) if kind == 0xCAC1 else fill * (n // 4)
                size -= n


def unsparse(path):
    """Yields the pieces of the raw image, without the empty end."""
    piece = PIECE_MB << 20
    raw, held = bytearray(), []
    for block in chunks_of(path):
        raw += block
        while len(raw) >= piece:
            data = bytes(raw[:piece])
            del raw[:piece]
            # Empty pieces wait until something follows them
            if data.count(0) != piece:
                yield from held
                held = []
            held.append(data)
    if raw.count(0) != len(raw):
        yield from held
        held = [bytes(raw)]
    last = len(held[0].rstrip(b"\0"))
    yield held[0][:(last + 4095) // 4096 * 4096]


def pack(data):
    return hashlib.sha256(data).hexdigest(), len(data), gzip.compress(data, 6, mtime=0)


def pack_all(pieces, jobs=4):
    """Compresses the pieces in order, with no more than jobs of them in memory."""
    with ThreadPoolExecutor(jobs) as pool:
        queue = []
        for data in pieces:
            queue.append(pool.submit(pack, data))
            if len(queue) >= jobs:
                yield queue.pop(0).result()
        for job in queue:
            yield job.result()


def main():
    out, bootchain, version, target = sys.argv[1:5]
    here = os.path.dirname(os.path.abspath(__file__))
    read = lambda *p: open(os.path.join(*p), "rb").read()
    boot = read(out, "boot.img")
    lk = read(bootchain, "emmc_appsboot.mbn")
    twrp = read(bootchain, "twrp-cityman-a16.img")
    assert boot[:8] == twrp[:8] == b"ANDROID!"
    sdk = re.search(rb"^ro.build.version.sdk=(\d+)$", read(out, "system", "build.prop"),
                    re.M).group(1).decode()
    date = re.search(rb"next-[0-9a-f]+-(20\d{6})\0", lk).group(1).decode()
    sha = lambda b: hashlib.sha256(b).hexdigest()

    pieces = list(pack_all(unsparse(os.path.join(out, "super.img"))))
    conf = [f"VERSION='{version}'", f"SYSTEM_SIZE={SYSTEM_SIZE}",
            f"SDK={sdk}", f"PIECE_MB={PIECE_MB}", f"PIECES={len(pieces)}",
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
