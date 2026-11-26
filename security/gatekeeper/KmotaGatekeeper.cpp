/*
 * SPDX-FileCopyrightText: The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */

#define LOG_TAG "KmotaGatekeeper"

#include "KmotaGatekeeper.h"

#include <log/log.h>
#include <string.h>

extern "C" {
struct QSEECom_handle {
    unsigned char* ion_sbuffer;
};
int QSEECom_start_app(struct QSEECom_handle** handle, const char* path, const char* fname,
                      uint32_t sb_size);
int QSEECom_shutdown_app(struct QSEECom_handle** handle);
int QSEECom_send_cmd(struct QSEECom_handle* handle, void* send_buf, uint32_t sbuf_len,
                     void* rcv_buf, uint32_t rbuf_len);
}

namespace {

constexpr uint32_t kCmdEnroll = 0x1001;
constexpr uint32_t kCmdVerify = 0x1002;
constexpr uint32_t kCmdDeleteUser = 0x1003;
constexpr uint32_t kCmdDeleteAllUsers = 0x1004;

/* requests: a header of eight 32-bit words, then the data the words point at */
constexpr size_t kHeaderLen = 32;
constexpr uint32_t kBufLen = 8192;
constexpr uint32_t kRspOffset = 4096;

void put32(std::vector<uint8_t>* v, size_t off, uint32_t x) {
    memcpy(v->data() + off, &x, sizeof(x));
}

/* appends data and points the (offset, length) words at index w to it */
void put_blob(std::vector<uint8_t>* v, int w, const std::vector<uint8_t>& data) {
    put32(v, w * 4, data.empty() ? 0 : v->size());
    put32(v, w * 4 + 4, data.size());
    v->insert(v->end(), data.begin(), data.end());
}

}  // namespace

KmotaGatekeeper::~KmotaGatekeeper() {
    if (handle_) QSEECom_shutdown_app(&handle_);
}

bool KmotaGatekeeper::open() {
    if (QSEECom_start_app(&handle_, "/vendor/firmware_mnt/image", "kmota", kBufLen)) {
        ALOGE("can't start kmota");
        handle_ = nullptr;
        return false;
    }
    return true;
}

/*
 * Responses: status, then (offset, length) of the data the command returns,
 * the offset counted from the start of the response.
 */
int KmotaGatekeeper::call(const std::vector<uint8_t>& req, std::vector<uint8_t>* data) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!handle_ || req.size() > kRspOffset) return -1;

    unsigned char* sb = handle_->ion_sbuffer;
    memset(sb, 0, kBufLen);
    memcpy(sb, req.data(), req.size());
    uint32_t req_len = (req.size() + 63) & ~63u;
    if (QSEECom_send_cmd(handle_, sb, req_len, sb + kRspOffset, kBufLen - kRspOffset)) return -1;

    const unsigned char* rsp = sb + kRspOffset;
    int32_t status;
    memcpy(&status, rsp, sizeof(status));
    if (status) return status;
    if (data) {
        uint32_t off, len;
        memcpy(&off, rsp + 4, 4);
        memcpy(&len, rsp + 8, 4);
        if (off < 12 || off > kBufLen - kRspOffset || len > kBufLen - kRspOffset - off) {
            ALOGE("bad response: data at %u, %u bytes", off, len);
            return -1;
        }
        data->assign(rsp + off, rsp + off + len);
    }
    return 0;
}

int KmotaGatekeeper::enroll(uint32_t uid, const std::vector<uint8_t>& cur_handle,
                            const std::vector<uint8_t>& cur_password,
                            const std::vector<uint8_t>& password, std::vector<uint8_t>* handle) {
    std::vector<uint8_t> req(kHeaderLen);
    put32(&req, 0, kCmdEnroll);
    put32(&req, 4, uid);
    put_blob(&req, 2, cur_handle);
    put_blob(&req, 4, cur_password);
    put_blob(&req, 6, password);
    return call(req, handle);
}

int KmotaGatekeeper::verify(uint32_t uid, uint64_t challenge, const std::vector<uint8_t>& handle,
                            const std::vector<uint8_t>& password, std::vector<uint8_t>* token) {
    std::vector<uint8_t> req(kHeaderLen);
    put32(&req, 0, kCmdVerify);
    put32(&req, 4, uid);
    memcpy(req.data() + 8, &challenge, sizeof(challenge));
    put_blob(&req, 4, handle);
    put_blob(&req, 6, password);
    return call(req, token);
}

int KmotaGatekeeper::delete_user(uint32_t uid) {
    std::vector<uint8_t> req(8);
    put32(&req, 0, kCmdDeleteUser);
    put32(&req, 4, uid);
    return call(req, nullptr);
}

int KmotaGatekeeper::delete_all_users() {
    std::vector<uint8_t> req(4);
    put32(&req, 0, kCmdDeleteAllUsers);
    return call(req, nullptr);
}
