#!/usr/bin/env python3
#
# SPDX-FileCopyrightText: The LineageOS Project
# SPDX-License-Identifier: Apache-2.0
#
"""Makes the recovery zip of the mainline build.

make-zip.py <product out> <bootchain of device/msft/cityman> <version> <zip>

Takes super.img (sparse), boot.img and system/build.prop from the product
directory, the LK from the 3.10 device tree, the TWRP from recovery/, the browser
from browser/ (fetch.sh first) and the backup of the add-ons from vendor/lineage.
Pieces of 256 MiB, each compressed on its own: the busybox of the recovery cannot
read zip files past 4 GiB.

The zip is signed with the test keys and says what it holds: the Updater
application asks for both. The builds after lineage-24.0-20261226 have keys of
their own, but the ones up to there ask for the test key, and all of them take
it. With <product out> somewhere else, set ANDROID_BUILD_TOP to the build tree.
"""
import gzip
import hashlib
import itertools
import os
import re
import struct
import subprocess
import sys
import tempfile
import zipfile
from concurrent.futures import ThreadPoolExecutor

PIECE_MB = 256
SYSTEM_SIZE = 3221225472
# The vendor partition of the 3.10 builds
OEM_SIZE = 260 << 20
# The recoveries that get replaced, <size>:<sha256>: twrp.img of the official
# installer, twrp-cityman-a16.img of the 3.10 builds and the older
# recovery/twrp-cityman.img of this one
TWRP_OLD = ("35651584:02a9c3105f50033dbb72b9948befe9be74299ee2ca1b09ea594e40ad168b9704",
            "18530304:35f4cd822caec6b5cd8b981b86f6e78169c318bca470d2e1b6bb4c5b319d8233",
            "18501632:e20a6649519361c4830f6933a7861e18ac5ee4195f4759a2842b1e64942f9aa8")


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


def system_free_kb(data):
    """What is left in the system partition, from the start of the raw super.img:
    the metadata of the logical partitions, then the ext4 superblock."""
    number = lambda kind, at: struct.unpack_from(kind, data, at)[0]
    header = 12288
    assert data[header:header + 4] == b"0PLA", "super.img has no metadata"
    tables = header + number("<I", header + 8)
    partitions, count, size, extents, _, extent = struct.unpack_from("<6I", data, header + 80)
    for i in range(count):
        entry = tables + partitions + i * size
        if data[entry:entry + 36].rstrip(b"\0") != b"system":
            continue
        first = tables + extents + number("<I", entry + 40) * extent
        superblock = number("<Q", first + 12) * 512 + 1024
        assert number("<H", superblock + 56) == 0xEF53, "the system is not ext4"
        # ext4 keeps up to 4096 blocks for itself
        blocks, free = number("<I", superblock + 4), number("<I", superblock + 12)
        return free - min(blocks // 50, 4096) << number("<I", superblock + 24)
    raise ValueError("super.img has no system partition")


def browser_image(out, folder):
    """The image of /oem: the browser with its libraries out of the APK, where the
    system looks for those of an app that comes with the ROM."""
    conf = dict(line.split("=", 1) for line in
                open(os.path.join(folder, "browser.conf")).read().splitlines()
                if "=" in line and not line.startswith("#"))
    apk = os.path.join(folder, conf["APK"])
    assert os.path.exists(apk), "no browser: run browser/fetch.sh"
    data = open(apk, "rb").read()
    assert hashlib.sha256(data).hexdigest() == conf["SHA256"], apk + " is not the right one"
    with tempfile.TemporaryDirectory(dir=os.path.dirname(os.path.abspath(out))) as tmp:
        app = os.path.join(tmp, "oem", "app", "Browser")
        os.makedirs(os.path.join(app, "lib", "arm64"))
        with open(os.path.join(app, "Browser.apk"), "wb") as f:
            f.write(data)
        with zipfile.ZipFile(apk) as z:
            for name in z.namelist():
                if name.startswith("lib/arm64-v8a/") and name.endswith(".so"):
                    with open(os.path.join(app, "lib", "arm64", os.path.basename(name)), "wb") as f:
                        f.write(z.read(name))
        for top, folders, files in os.walk(os.path.join(tmp, "oem")):
            os.chmod(top, 0o755)
            for name in files:
                os.chmod(os.path.join(top, name), 0o644)
        image = os.path.join(tmp, "oem.img")
        subprocess.run([os.path.join(build_top(out), "out", "host", "linux-x86", "bin", "mkfs.erofs"),
                        "--quiet", "-zlz4hc,9", "-C65536", "--all-root", "-T0",
                        "-U00000000-0000-0000-0000-000000000000", image, os.path.join(tmp, "oem")],
                       check=True)
        image = open(image, "rb").read()
    assert len(image) <= OEM_SIZE, "the browser is too big for its partition"
    return image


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


def proto(field, value):
    """One field of a protocol buffers message."""
    def varint(n):
        data = bytearray()
        while n > 127:
            data.append(n & 127 | 128)
            n >>= 7
        return bytes(data) + bytes([n])
    if isinstance(value, int):
        return varint(field << 3) + varint(value)
    value = value.encode() if isinstance(value, str) else value
    return varint(field << 3 | 2) + varint(len(value)) + value


def metadata(props):
    """What the zip holds, as text and as an OtaMetadata message."""
    devices = ["cityman", "cityman_mainline"]
    build, incremental, date, sdk, patch = (props["ro." + name] for name in (
        "system.build.fingerprint", "build.version.incremental", "build.date.utc",
        "build.version.sdk", "build.version.security_patch"))
    text = "".join(f"{key}={value}\n" for key, value in (
        ("ota-required-cache", 0), ("ota-type", "BLOCK"), ("post-build", build),
        ("post-build-incremental", incremental), ("post-sdk-level", sdk),
        ("post-security-patch-level", patch), ("post-timestamp", date),
        ("pre-device", ",".join(devices))))
    before = b"".join(proto(1, device) for device in devices)
    after = (proto(1, "cityman_mainline") + proto(2, build) + proto(3, incremental) +
             proto(4, int(date)) + proto(5, sdk) + proto(6, patch))
    return text, proto(1, 2) + proto(5, before) + proto(6, after)


def build_top(out):
    return os.environ.get("ANDROID_BUILD_TOP", os.path.join(out, "..", "..", "..", ".."))


def sign(out, unsigned, target):
    """Signs the whole file, with the tool and the keys of the build tree."""
    top = build_top(out)
    host = os.path.join(top, "out", "host", "linux-x86")
    key = os.path.join(top, "build", "make", "target", "product", "security", "testkey")
    subprocess.run([os.path.join(top, "prebuilts/jdk/jdk21/linux-x86/bin/java"),
                    "-Djava.library.path=" + os.path.join(host, "lib64"), "-jar",
                    os.path.join(host, "framework", "signapk.jar"), "-w",
                    key + ".x509.pem", key + ".pk8", unsigned, target], check=True)


def main():
    out, bootchain, version, target = sys.argv[1:5]
    here = os.path.dirname(os.path.abspath(__file__))
    read = lambda *p: open(os.path.join(*p), "rb").read()
    boot = read(out, "boot.img")
    lk = read(bootchain, "emmc_appsboot.mbn")
    twrp = read(here, "..", "recovery", "twrp-cityman.img")
    assert boot[:8] == twrp[:8] == b"ANDROID!"
    props = dict(line.split("=", 1) for line in
                 read(out, "system", "build.prop").decode().splitlines()
                 if "=" in line and not line.startswith("#"))
    date = re.search(rb"next-[0-9a-f]+-(20\d{6})\0", lk).group(1).decode()
    sha = lambda b: hashlib.sha256(b).hexdigest()

    oem = browser_image(out, os.path.join(here, "..", "browser"))
    raw = unsparse(os.path.join(out, "super.img"))
    first = next(raw)
    free = system_free_kb(first)
    pieces = list(pack_all(itertools.chain([first], raw)))
    del first
    conf = [f"VERSION='{version}'", f"SYSTEM_SIZE={SYSTEM_SIZE}",
            f"SDK={props['ro.build.version.sdk']}", f"PIECE_MB={PIECE_MB}", f"PIECES={len(pieces)}",
            f"BOOT_SHA256={sha(boot)}", f"LK_SHA256={sha(lk)}", f"LK_DATE={date}",
            f"OEM_SHA256={sha(oem)}", f"OEM_SIZE={len(oem)}",
            f"SYSTEM_FREE_KB={free}", f"TWRP_SHA256={sha(twrp)}", f"TWRP_OLD='{' '.join(TWRP_OLD)}'"]
    for i, (digest, size, _) in enumerate(pieces):
        conf += [f"PIECE_{i}={digest}", f"BYTES_{i}={size}"]

    # Nothing gets smaller, and the unzip of the recovery can read it once signed
    unsigned = target + ".unsigned"
    with zipfile.ZipFile(unsigned, "w", zipfile.ZIP_STORED, allowZip64=False) as z:
        def add(name, data):
            info = zipfile.ZipInfo(name, (2009, 1, 1, 0, 0, 0))
            info.external_attr = 0o755 << 16
            z.writestr(info, data)
        text, message = metadata(props)
        add("META-INF/com/android/metadata", text)
        add("META-INF/com/android/metadata.pb", message)
        base = "META-INF/com/google/android/"
        add(base + "update-binary", read(here, "update-binary"))
        add(base + "updater-script", b"# update-binary does everything\n")
        add("install.conf", "\n".join(conf) + "\n")
        add("bootchain.sh", read(here, "bootchain.sh"))
        add("map-super.sh", read(here, "..", "recovery", "map-super.sh"))
        add("dm-linear", read(here, "dm-linear"))
        for name in "backuptool.sh", "backuptool.functions":
            add(name, read(build_top(out), "vendor/lineage/prebuilt/common/bin", name))
        add("boot.img", boot)
        add("emmc_appsboot.mbn", lk)
        add("twrp.img", twrp)
        add("oem.img", oem)
        for i, (_, _, data) in enumerate(pieces):
            add(f"super.{i:02d}.gz", data)
    try:
        sign(out, unsigned, target)
    finally:
        os.remove(unsigned)
    print(target, os.path.getsize(target), "LK", date, len(pieces), "pieces,",
          free >> 10, "MB free in the system")


if __name__ == "__main__":
    main()
