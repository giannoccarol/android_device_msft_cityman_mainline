/*
 * SPDX-FileCopyrightText: The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 *
 * Gatekeeper on the TrustZone gatekeeper in the kmota app. That app never
 * throttles wrong passwords, so this service enforces the retry timeouts AOSP's
 * gatekeeper uses, with failure records in /data/vendor/gatekeeper.
 */

#define LOG_TAG "android.hardware.gatekeeper@1.0-service.oneplus2"

#include <android/hardware/gatekeeper/1.0/IGatekeeper.h>
#include <hidl/HidlTransportSupport.h>
#include <log/log.h>

#include <fcntl.h>
#include <stdio.h>
#include <time.h>
#include <unistd.h>

#include <errno.h>
#include <string.h>

#include "KmotaGatekeeper.h"

#include <mutex>
#include <string>

using ::android::sp;
using ::android::hardware::hidl_vec;
using ::android::hardware::Return;
using ::android::hardware::Void;
using ::android::hardware::gatekeeper::V1_0::GatekeeperResponse;
using ::android::hardware::gatekeeper::V1_0::GatekeeperStatusCode;
using ::android::hardware::gatekeeper::V1_0::IGatekeeper;

namespace {

constexpr uint64_t kOneMinute = 60 * 1000;
constexpr uint64_t kOneHour = 60 * kOneMinute;
constexpr uint64_t kOneDay = 24 * kOneHour;

/* timeout in ms after this many failures, as system/gatekeeper */
constexpr uint64_t kTimeoutTable[] = {
        0, 0, 0, 0, 0,
        kOneMinute, 5 * kOneMinute, 15 * kOneMinute, 30 * kOneMinute, 90 * kOneMinute,
        4 * kOneHour, 12 * kOneHour, 36 * kOneHour, 4 * kOneDay, 12 * kOneDay,
        36 * kOneDay, 100 * kOneDay, 300 * kOneDay, 900 * kOneDay,
};
constexpr uint32_t kMaxFailures = sizeof(kTimeoutTable) / sizeof(kTimeoutTable[0]);

struct FailureRecord {
    uint32_t failures;
    uint32_t reserved;
    uint64_t last_checked;  /* ms of CLOCK_BOOTTIME at the last failure */
};

uint64_t now_ms() {
    struct timespec ts;
    clock_gettime(CLOCK_BOOTTIME, &ts);
    return ts.tv_sec * 1000ull + ts.tv_nsec / 1000000;
}

uint64_t timeout_for(uint32_t failures) {
    return kTimeoutTable[failures < kMaxFailures ? failures : kMaxFailures - 1];
}

std::string record_path(uint32_t uid) {
    return "/data/vendor/gatekeeper/failures." + std::to_string(uid);
}

FailureRecord read_record(uint32_t uid) {
    FailureRecord r = {};
    int fd = open(record_path(uid).c_str(), O_RDONLY | O_CLOEXEC);
    if (fd >= 0) {
        if (read(fd, &r, sizeof(r)) != sizeof(r)) r = {};
        close(fd);
    }
    return r;
}

bool write_record(uint32_t uid, const FailureRecord& r) {
    std::string path = record_path(uid), tmp = path + ".tmp";
    int fd = open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (fd < 0) {
        ALOGE("can't write %s: %s", tmp.c_str(), strerror(errno));
        return false;
    }
    bool ok = write(fd, &r, sizeof(r)) == sizeof(r) && fsync(fd) == 0;
    close(fd);
    return ok && rename(tmp.c_str(), path.c_str()) == 0;
}

void clear_record(uint32_t uid) {
    unlink(record_path(uid).c_str());
}

GatekeeperResponse timeout_response(uint64_t ms) {
    GatekeeperResponse rsp;
    rsp.code = GatekeeperStatusCode::ERROR_RETRY_TIMEOUT;
    rsp.timeout = ms > INT32_MAX ? INT32_MAX : static_cast<uint32_t>(ms);
    return rsp;
}

/*
 * The remaining timeout before another attempt, or 0. A record from an
 * earlier boot (its timestamp ahead of the clock) restarts its timeout.
 */
uint64_t pending_timeout(uint32_t uid, FailureRecord* r, uint64_t now) {
    if (r->failures >= kMaxFailures) return INT32_MAX;
    uint64_t timeout = timeout_for(r->failures);
    if (!timeout) return 0;
    if (now <= r->last_checked) {
        r->last_checked = now;
        write_record(uid, *r);
        return timeout;
    }
    if (now < r->last_checked + timeout) return r->last_checked + timeout - now;
    return 0;
}

class Gatekeeper : public IGatekeeper {
  public:
    explicit Gatekeeper(KmotaGatekeeper* tz) : tz_(tz) {}

    Return<void> enroll(uint32_t uid, const hidl_vec<uint8_t>& currentPasswordHandle,
                        const hidl_vec<uint8_t>& currentPassword,
                        const hidl_vec<uint8_t>& desiredPassword, enroll_cb cb) override {
        std::lock_guard<std::mutex> lock(mutex_);
        GatekeeperResponse rsp;

        bool changing = currentPasswordHandle.size() && currentPassword.size();
        FailureRecord rec = {};
        if (changing) {
            uint64_t now = now_ms();
            rec = read_record(uid);
            uint64_t wait = pending_timeout(uid, &rec, now);
            if (wait) {
                cb(timeout_response(wait));
                return Void();
            }
        }

        std::vector<uint8_t> handle;
        int ret = tz_->enroll(uid, currentPasswordHandle, currentPassword, desiredPassword,
                              &handle);
        if (!ret) {
            clear_record(uid);
            rsp.data = handle;
            rsp.code = GatekeeperStatusCode::STATUS_OK;
        } else if (ret > 0) {
            rsp = timeout_response(ret);
        } else {
            if (changing) count_failure(uid, &rec, &rsp);
            else rsp.code = GatekeeperStatusCode::ERROR_GENERAL_FAILURE;
        }
        cb(rsp);
        return Void();
    }

    Return<void> verify(uint32_t uid, uint64_t challenge,
                        const hidl_vec<uint8_t>& enrolledPasswordHandle,
                        const hidl_vec<uint8_t>& providedPassword, verify_cb cb) override {
        std::lock_guard<std::mutex> lock(mutex_);
        GatekeeperResponse rsp;

        uint64_t now = now_ms();
        FailureRecord rec = read_record(uid);
        uint64_t wait = pending_timeout(uid, &rec, now);
        if (wait) {
            cb(timeout_response(wait));
            return Void();
        }

        std::vector<uint8_t> token;
        int ret = tz_->verify(uid, challenge, enrolledPasswordHandle, providedPassword, &token);
        if (!ret) {
            if (rec.failures) clear_record(uid);
            rsp.data = token;
            rsp.code = GatekeeperStatusCode::STATUS_OK;
        } else if (ret > 0) {
            rsp = timeout_response(ret);
        } else {
            count_failure(uid, &rec, &rsp);
        }
        cb(rsp);
        return Void();
    }

    Return<void> deleteUser(uint32_t uid, deleteUser_cb cb) override {
        std::lock_guard<std::mutex> lock(mutex_);
        GatekeeperResponse rsp;
        clear_record(uid);
        rsp.code = tz_->delete_user(uid) ? GatekeeperStatusCode::ERROR_GENERAL_FAILURE
                                         : GatekeeperStatusCode::STATUS_OK;
        cb(rsp);
        return Void();
    }

    Return<void> deleteAllUsers(deleteAllUsers_cb cb) override {
        std::lock_guard<std::mutex> lock(mutex_);
        GatekeeperResponse rsp;
        rsp.code = tz_->delete_all_users() ? GatekeeperStatusCode::ERROR_GENERAL_FAILURE
                                           : GatekeeperStatusCode::STATUS_OK;
        cb(rsp);
        return Void();
    }

  private:
    /* a wrong password: count it, answer with the timeout it now earns */
    void count_failure(uint32_t uid, FailureRecord* rec, GatekeeperResponse* rsp) {
        rec->failures++;
        rec->last_checked = now_ms();
        write_record(uid, *rec);
        uint64_t timeout = timeout_for(rec->failures);
        ALOGI("uid %u: %u failed attempt(s), next in %llu ms", uid, rec->failures,
              (unsigned long long)timeout);
        if (timeout) *rsp = timeout_response(timeout);
        else rsp->code = GatekeeperStatusCode::ERROR_GENERAL_FAILURE;
    }

    KmotaGatekeeper* tz_;
    std::mutex mutex_;
};

}  // namespace

int main() {
    static KmotaGatekeeper tz;
    LOG_ALWAYS_FATAL_IF(!tz.open(), "can't reach the gatekeeper in TrustZone");

    ::android::hardware::configureRpcThreadpool(1, true);
    sp<IGatekeeper> gk = new Gatekeeper(&tz);
    LOG_ALWAYS_FATAL_IF(gk->registerAsService() != ::android::OK, "can't register");
    ::android::hardware::joinRpcThreadpool();
    return 1;
}
