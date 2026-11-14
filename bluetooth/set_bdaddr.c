/*
 * SPDX-FileCopyrightText: The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 *
 * The QCA6174 has no Bluetooth address of its own, so the kernel keeps the
 * controller unconfigured until it is given one. Hand it the address of the
 * phone, from .bt_nv.bin on the persist partition, through the management
 * socket.
 */

#include <fcntl.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#define BTPROTO_HCI 1
#define HCI_DEV_NONE 0xffff
#define HCI_CHANNEL_CONTROL 3

#define MGMT_OP_SET_PUBLIC_ADDRESS 0x0039
#define MGMT_EV_CMD_COMPLETE 0x0001
#define MGMT_EV_CMD_STATUS 0x0002

#define NV_PATH "/mnt/vendor/persist/.bt_nv.bin"
#define NV_ITEM_BD_ADDR 1
#define BD_ADDR_LEN 6

#define TRIES 240
#define RETRY_MS 500

struct sockaddr_hci {
    sa_family_t hci_family;
    unsigned short hci_dev;
    unsigned short hci_channel;
};

/* Returns the management status, or -1 when the socket could not be used. */
static int set_public_address(const uint8_t *addr) {
    struct sockaddr_hci sa = {
            .hci_family = AF_BLUETOOTH,
            .hci_dev = HCI_DEV_NONE,
            .hci_channel = HCI_CHANNEL_CONTROL,
    };
    uint8_t cmd[6 + BD_ADDR_LEN] = {
            MGMT_OP_SET_PUBLIC_ADDRESS & 0xff, MGMT_OP_SET_PUBLIC_ADDRESS >> 8,
            0, 0, /* hci0 */
            BD_ADDR_LEN, 0,
    };
    uint8_t ev[64];
    int status = -1;
    int fd;

    fd = socket(AF_BLUETOOTH, SOCK_RAW | SOCK_CLOEXEC, BTPROTO_HCI);
    if (fd < 0) return -1;

    if (bind(fd, (struct sockaddr *)&sa, sizeof(sa)) < 0) goto out;

    memcpy(cmd + 6, addr, BD_ADDR_LEN);
    if (write(fd, cmd, sizeof(cmd)) != sizeof(cmd)) goto out;

    for (;;) {
        struct pollfd pfd = {.fd = fd, .events = POLLIN};
        ssize_t len;
        uint16_t event, opcode;

        if (poll(&pfd, 1, 5000) <= 0) break;

        len = read(fd, ev, sizeof(ev));
        if (len < 9) continue;

        event = ev[0] | ev[1] << 8;
        opcode = ev[6] | ev[7] << 8;
        if ((event == MGMT_EV_CMD_COMPLETE || event == MGMT_EV_CMD_STATUS) &&
            opcode == MGMT_OP_SET_PUBLIC_ADDRESS) {
            status = ev[8];
            break;
        }
    }

out:
    close(fd);
    return status;
}

int main(void) {
    uint8_t nv[3 + BD_ADDR_LEN];
    int fd, i;

    fd = open(NV_PATH, O_RDONLY | O_CLOEXEC);
    if (fd < 0 || read(fd, nv, sizeof(nv)) != sizeof(nv) || nv[0] != NV_ITEM_BD_ADDR ||
        nv[2] != BD_ADDR_LEN) {
        fprintf(stderr, "no Bluetooth address in " NV_PATH "\n");
        return 1;
    }
    close(fd);

    /* The controller only shows up once its driver has loaded the firmware. */
    for (i = 0; i < TRIES; i++) {
        if (set_public_address(nv + 3) == 0) return 0;
        usleep(RETRY_MS * 1000);
    }

    fprintf(stderr, "could not set the Bluetooth address\n");
    return 1;
}
