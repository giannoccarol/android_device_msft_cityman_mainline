/*
 * SPDX-FileCopyrightText: The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 *
 * Loads QSEE apps at boot, as the vendor qseecomd did: the keymaster HAL runs
 * as nobody and can't read the firmware partition, so it only attaches to an
 * app loaded here. Apps stay loaded after this exits.
 */

#define LOG_TAG "qseecom_loader"

#include <log/log.h>
#include <stdint.h>
#include <stdio.h>

extern "C" {
struct QSEECom_handle {
    unsigned char* ion_sbuffer;
};
int QSEECom_start_app(struct QSEECom_handle** handle, const char* path, const char* fname,
                      uint32_t sb_size);
int QSEECom_shutdown_app(struct QSEECom_handle** handle);
}

int main(int argc, char** argv) {
    int failed = 0;
    for (int i = 1; i < argc; i++) {
        QSEECom_handle* h = nullptr;
        if (QSEECom_start_app(&h, "/vendor/firmware_mnt/image", argv[i], 4096)) {
            ALOGE("loading %s failed", argv[i]);
            failed++;
            continue;
        }
        ALOGI("%s loaded", argv[i]);
        QSEECom_shutdown_app(&h);
    }
    return failed ? 1 : 0;
}
