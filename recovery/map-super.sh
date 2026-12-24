#!/sbin/sh
#
# SPDX-FileCopyrightText: The LineageOS Project
# SPDX-License-Identifier: Apache-2.0
#
# Gives the recovery the system and vendor partitions of both builds of this
# phone as /dev/block/mapper/<name>. The build with the 3.10 kernel has them in
# partitions of their own. The mainline build has them inside a super partition
# in the place of system: the recovery's kernel sees them through loop devices.

BLK=${CITYMAN_BLK:-/dev/block/platform/soc.0/f9824900.sdhci/by-name}
MAP=${CITYMAN_MAP:-/dev/block/mapper}
SUPER=$BLK/system

# number <offset>: a little endian number of 4 bytes of the super partition. The
# hexdump of the recovery does not know longer ones
number() { hexdump -v -s "$1" -n 4 -e '1/4 "%u"' "$SUPER"; }

# offset_of <name>: where a partition starts, in bytes. Only the first slot of
# the metadata is read: a phone without A/B slots has no other
offset_of() {
	header=12288
	tables=$((header + $(number $((header + 8)))))
	partitions=$((tables + $(number $((header + 80)))))
	extents=$((tables + $(number $((header + 92)))))
	i=$(number $((header + 84)))
	while [ "$i" -gt 0 ]; do
		i=$((i - 1))
		entry=$((partitions + i * $(number $((header + 88)))))
		name=$(dd if="$SUPER" bs=1 skip=$entry count=36 2>/dev/null | tr -d '\000')
		[ "$name" = "$1" ] || continue
		# In one piece: the installer writes them so
		[ "$(number $((entry + 44)))" = 1 ] || return 1
		extent=$((extents + $(number $((entry + 40))) * $(number $((header + 100)))))
		start=$(($(number $((extent + 12))) + ($(number $((extent + 16))) << 32)))
		echo $((start * 512))
		return 0
	done
	return 1
}

# The names of the partitions where Android has them today. The mainline build
# writes them so in the block map of an update that comes from the Updater app
NAMES=${CITYMAN_NAMES:-/dev/block/by-name}
[ -e "$NAMES" ] || ln -s "$BLK" "$NAMES"

mkdir -p "$MAP"
magic=$(dd if="$SUPER" bs=1 skip=4096 count=4 2>/dev/null)
n=6
for name in system vendor; do
	loop=/dev/block/loop$n
	if [ "$magic" != gDla ]; then
		ln -sf "$BLK/$name" "$MAP/$name"
	elif offset=$(offset_of $name); then
		# ueventd may not have come to it yet
		[ -b $loop ] || mknod $loop b 7 $n 2>/dev/null
		losetup -d $loop 2>/dev/null
		losetup -o "$offset" $loop "$SUPER" && ln -sf $loop "$MAP/$name"
		n=$((n + 1))
	fi
done
