#!/sbin/sh
#
# SPDX-FileCopyrightText: The LineageOS Project
# SPDX-License-Identifier: Apache-2.0
#
# Gives the recovery the system and vendor partitions of both builds of this
# phone as /dev/block/mapper/<name>. The build with the 3.10 kernel has them in
# partitions of their own. The mainline build has them inside a super partition
# in the place of system: the recovery's kernel sees them through loop devices,
# or through the device mapper where it cannot read those (twrp-cityman-a16.img).

BLK=${CITYMAN_BLK:-/dev/block/platform/soc.0/f9824900.sdhci/by-name}
MAP=${CITYMAN_MAP:-/dev/block/mapper}
SUPER=$BLK/system
# Comes with the installation zip, next to this script. The recoveries that have
# this script in their ramdisk read loop devices and do without
DM=${CITYMAN_DM:-${0%/*}/dm-linear}

# number <offset>: a little endian number of 4 bytes of the super partition. The
# hexdump of the recovery does not know longer ones
number() { hexdump -v -s "$1" -n 4 -e '1/4 "%u"' "$SUPER"; }

# place_of <name>: first sector of a partition, and how many it has. Only the
# first slot of the metadata is read: a phone without A/B slots has no other
place_of() {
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
		length=$(($(number $extent) + ($(number $((extent + 4))) << 32)))
		echo $start $length
		return 0
	done
	return 1
}

readable() { [ "$(dd if="$1" bs=4096 count=1 2>/dev/null | wc -c)" -eq 4096 ]; }

# mapped <name> <first sector> <sectors>: the same through the device mapper
mapped() {
	[ -f "$DM" ] || return 1
	disk=$(cat "/sys/class/block/$(basename "$(readlink -f "$SUPER")")/dev")
	node=$("$DM" "$1" "$disk" "$2" "$3") && ln -sf "/dev/block/$node" "$MAP/$1"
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
	elif place=$(place_of $name); then
		# ueventd may not have come to it yet
		[ -b $loop ] || mknod $loop b 7 $n 2>/dev/null
		losetup -d $loop 2>/dev/null
		losetup -o $((${place% *} * 512)) $loop "$SUPER" && ln -sf $loop "$MAP/$name"
		readable $loop || { losetup -d $loop 2>/dev/null; mapped $name $place; }
		n=$((n + 1))
	fi
done
