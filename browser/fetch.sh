#!/bin/bash
#
# SPDX-FileCopyrightText: The LineageOS Project
# SPDX-License-Identifier: Apache-2.0
#
# Downloads the browser of the ROM from Mozilla and checks it. The file is too
# big for GitHub, so it is not in this repository.

set -e
cd "$(dirname "$0")"
. ./browser.conf
check() { echo "$SHA256  $1" | sha256sum -c --status; }
if check "$APK" 2>/dev/null; then echo "$APK: already here"; exit 0; fi
curl -fL -o "$APK.part" "$URL"
check "$APK.part" || { rm -f "$APK.part"; echo "$APK: not the expected file" >&2; exit 1; }
mv "$APK.part" "$APK"
echo "$APK: ok"
