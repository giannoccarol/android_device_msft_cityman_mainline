// SPDX-FileCopyrightText: The LineageOS Project
// SPDX-License-Identifier: Apache-2.0
/*
 * dm-linear NAME MAJOR:MINOR START SECTORS
 *
 * Makes a block device out of a piece of another one, as Android does with the
 * partitions inside super, and prints its name (dm-0). START and SECTORS are in
 * sectors of 512 bytes.
 *
 * map-super.sh uses it in the recoveries whose 3.10 kernel can not read a loop
 * device on top of a partition (twrp-cityman-a16.img). It needs nothing of the
 * recovery: no C library, only the nolibc headers of the kernel. Built with
 *
 *   make -C <linux> ARCH=arm64 O=<out> INSTALL_HDR_PATH=<headers> headers_install
 *   clang --target=aarch64-linux-gnu -Os -s -static -nostdlib -nostdinc \
 *     -ffreestanding -fno-stack-protector -fno-builtin -fuse-ld=lld \
 *     -isystem <headers>/include -I<linux>/tools/include/nolibc \
 *     -include <linux>/tools/include/nolibc/nolibc.h -o dm-linear dm-linear.c
 */
#include <linux/dm-ioctl.h>

/* The misc device of the device mapper has always had this number */
#define CONTROL		"/dev/device-mapper"
#define CONTROL_MAJOR	10
#define CONTROL_MINOR	236

static struct {
	struct dm_ioctl io;
	struct dm_target_spec target;
	char params[64];
} dm;

static int call(int fd, unsigned long request, const char *name)
{
	unsigned int targets = dm.io.target_count;

	memset(&dm.io, 0, sizeof(dm.io));
	dm.io.version[0] = DM_VERSION_MAJOR;
	dm.io.data_size = sizeof(dm);
	dm.io.data_start = sizeof(dm.io);
	dm.io.target_count = targets;
	strlcpy(dm.io.name, name, sizeof(dm.io.name));

	return ioctl(fd, request, &dm);
}

int main(int argc, char **argv)
{
	unsigned int major, minor;
	const char *name = argv[1];
	char node[32];
	int fd;

	if (argc != 5 || strlen(argv[2]) + strlen(argv[3]) + 2 > sizeof(dm.params)) {
		fprintf(stderr, "dm-linear NAME MAJOR:MINOR START SECTORS\n");
		return 2;
	}

	fd = open(CONTROL, O_RDWR);
	if (fd < 0) {
		mknod(CONTROL, S_IFCHR | 0600, makedev(CONTROL_MAJOR, CONTROL_MINOR));
		fd = open(CONTROL, O_RDWR);
	}
	if (fd < 0) {
		perror(CONTROL);
		return 1;
	}

	/* The one of an earlier run */
	call(fd, DM_DEV_REMOVE, name);

	if (call(fd, DM_DEV_CREATE, name)) {
		perror("create");
		return 1;
	}
	major = (dm.io.dev >> 8) & 0xfff;
	minor = (dm.io.dev & 0xff) | ((dm.io.dev >> 12) & 0xfff00);

	dm.io.target_count = 1;
	dm.target.length = strtoull(argv[4], NULL, 10);
	strlcpy(dm.target.target_type, "linear", sizeof(dm.target.target_type));
	strlcpy(dm.params, argv[2], sizeof(dm.params));
	strlcat(dm.params, " ", sizeof(dm.params));
	strlcat(dm.params, argv[3], sizeof(dm.params));
	if (call(fd, DM_TABLE_LOAD, name)) {
		perror("table");
		goto remove;
	}

	/* Without DM_SUSPEND_FLAG this starts it */
	dm.io.target_count = 0;
	if (call(fd, DM_DEV_SUSPEND, name)) {
		perror("start");
		goto remove;
	}

	/* ueventd may not have come to it yet */
	snprintf(node, sizeof(node), "/dev/block/dm-%u", minor);
	mknod(node, S_IFBLK | 0600, makedev(major, minor));
	printf("dm-%u\n", minor);
	return 0;

remove:
	call(fd, DM_DEV_REMOVE, name);
	return 1;
}
