/*
 * SPDX-FileCopyrightText: The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 *
 * The gatekeeper commands of the kmota TrustZone app (keymaster and
 * gatekeeper in one), from its traffic with the stock HAL module.
 */

#pragma once

#include <stdint.h>

#include <mutex>
#include <vector>

struct QSEECom_handle;

class KmotaGatekeeper {
  public:
    ~KmotaGatekeeper();

    bool open();

    /* 0 on success, the app's status (negative) or -1 on a transport error */
    int enroll(uint32_t uid, const std::vector<uint8_t>& cur_handle,
               const std::vector<uint8_t>& cur_password, const std::vector<uint8_t>& password,
               std::vector<uint8_t>* handle);
    int verify(uint32_t uid, uint64_t challenge, const std::vector<uint8_t>& handle,
               const std::vector<uint8_t>& password, std::vector<uint8_t>* token);
    int delete_user(uint32_t uid);
    int delete_all_users();

  private:
    int call(const std::vector<uint8_t>& req, std::vector<uint8_t>* data);

    QSEECom_handle* handle_ = nullptr;
    std::mutex mutex_;
};
