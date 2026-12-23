#!/sbin/sh
#
# SPDX-FileCopyrightText: The LineageOS Project
# SPDX-License-Identifier: Apache-2.0
#
# LK and recovery, from the zip of the 3.10 build (cityman-bootchain.sh). There
# the LK is replaced only when it is exactly the one of the official installer;
# here whenever its build date is older than the one this kernel needs.
#
#   bootchain.sh lk <new LK> <sha256> <date needed, YYYYMMDD> <status file>
#   bootchain.sh recovery <new image> <sha256> <status file> <size>:<sha256>...
#                         (the last ones: the recoveries that it replaces)
#
# The status file gets one word:
#   updated   written and checked
#   current   already there, or newer
#   unknown   (lk) no lk2nd build date in it: left as it is
#   other     (recovery) an image this zip does not know: left as it is
#   skipped   partition missing, not mountable or too small
#   badfile   the file in the zip is damaged
#   restored  (lk) writing failed, the old one is back
#   broken    (lk) writing failed and the old one could not be put back
#   failed    (recovery) written, but the check failed

BLK=${CITYMAN_BLK:-/dev/block/platform/soc.0/f9824900.sdhci/by-name}
sha() { sha256sum "$1" 2>/dev/null | cut -d' ' -f1; }
say() { echo "$1" > "$status"; echo "bootchain $what: $1${2:+ ($2)}"; }

# lk2nd carries its version: ...-next-<commit>-<YYYYMMDD>[-dirty]
lk_date() {
	strings "$1" 2>/dev/null | sed -n 's/.*next-[0-9a-f]*-\(20[0-9][0-9][0-9][0-9][0-9][0-9]\).*/\1/p' | head -n 1
}

update_lk() {
	new=$1 new_sha=$2 need=$3 status=$4
	dev=$BLK/aboot
	mnt=${CITYMAN_TMP:-/tmp/cityman}/aboot
	keep=${CITYMAN_TMP:-/tmp/cityman}/lk.old
	lk=$mnt/emmc_appsboot.mbn
	mnt_rw() { mount -t vfat "$dev" "$mnt" 2>/dev/null; }
	written() {
		got=
		mount -t vfat -o ro "$dev" "$mnt" 2>/dev/null && got=$(sha "$lk")
		umount "$mnt" 2>/dev/null
		[ "$got" = "$1" ]
	}

	[ "$(sha "$new")" = "$new_sha" ] || { say badfile; return; }
	[ -e "$dev" ] || { say skipped "no aboot partition"; return; }
	mkdir -p "$mnt"
	umount "$mnt" 2>/dev/null
	mnt_rw || { say skipped "aboot not mountable"; return; }
	cur=$(sha "$lk")
	if [ -z "$cur" ]; then umount "$mnt"; say skipped "no LK in aboot"; return; fi
	if [ "$cur" = "$new_sha" ]; then umount "$mnt"; say current; return; fi
	have=$(lk_date "$lk")
	if [ -z "$have" ]; then umount "$mnt"; say unknown "$cur"; return; fi
	if [ "$have" -ge "$need" ]; then umount "$mnt"; say current "$have"; return; fi

	# One copy in memory to put back, and one in aboot when there is room
	cp "$lk" "$keep"
	[ "$(sha "$keep")" = "$cur" ] || { umount "$mnt"; say skipped "no copy"; return; }
	bak=$lk.$have
	if ! ls "$lk".* >/dev/null 2>&1; then
		if ! cp "$lk" "$bak" 2>/dev/null || [ "$(sha "$bak")" != "$cur" ]; then rm -f "$bak"; fi
	fi

	# In place: the directory entry of emmc_appsboot.mbn stays
	cat "$new" > "$lk"
	sync; umount "$mnt"
	if written "$new_sha"; then say updated "$have"; return; fi

	mnt_rw && cat "$keep" > "$lk"
	sync; umount "$mnt" 2>/dev/null
	if written "$cur"; then say restored; else say broken "$got"; fi
}

update_recovery() {
	new=$1 new_sha=$2 status=$3
	shift 3
	dev=$BLK/recovery

	[ "$(sha "$new")" = "$new_sha" ] || { say badfile; return; }
	[ -e "$dev" ] || { say skipped "no recovery partition"; return; }
	size=$(wc -c < "$new" | tr -d ' ')
	if [ -b "$dev" ]; then
		part=$(($(cat "/sys/class/block/$(basename "$(readlink -f "$dev")")/size") * 512))
	else
		part=$(wc -c < "$dev" | tr -d ' ')
	fi
	[ "$part" -ge "$size" ] || { say skipped "too small"; return; }

	cur=$(head -c "$size" "$dev" | sha256sum | cut -d' ' -f1)
	if [ "$cur" = "$new_sha" ]; then say current; return; fi
	if [ "$(head -c 8 "$dev" | tr -d '\0')" = "ANDROID!" ]; then
		known=
		for old in "$@"; do
			[ "$(head -c "${old%%:*}" "$dev" | sha256sum | cut -d' ' -f1)" != "${old#*:}" ] || known=1
		done
		[ -n "$known" ] || { say other; return; }
	fi

	dd if="$new" of="$dev" bs=1048576 conv=notrunc 2>/dev/null
	sync
	[ -b "$dev" ] && blockdev --flushbufs "$dev" 2>/dev/null
	echo 3 > /proc/sys/vm/drop_caches 2>/dev/null
	got=$(head -c "$size" "$dev" | sha256sum | cut -d' ' -f1)
	if [ "$got" = "$new_sha" ]; then say updated; else say failed "$got"; fi
}

what=$1
shift
case "$what" in
lk) update_lk "$@" ;;
recovery) update_recovery "$@" ;;
esac
exit 0
