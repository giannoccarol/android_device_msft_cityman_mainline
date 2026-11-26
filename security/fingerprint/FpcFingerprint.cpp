/*
 * SPDX-FileCopyrightText: The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 *
 * fingerprint HAL module (API 2.1) for the FPC1150 in the OnePlus 2's home
 * key, on its TrustZone app.
 *
 * One worker thread owns the sensor: it enrolls, authenticates, or, when
 * idle, turns a touch into a HOME key press as the stock software did. Every
 * HAL call first stops the worker (through a cancel pipe it polls on along
 * with the sensor's interrupt), does its work, then sets the worker going in
 * its next mode.
 */

#define LOG_TAG "FpcFingerprint"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <string.h>
#include <unistd.h>

#include <condition_variable>
#include <mutex>
#include <string>
#include <thread>

#include <hardware/fingerprint.h>
#include <hardware/hardware.h>
#include <log/log.h>

#include "FpcTa.h"

namespace {

constexpr const char* kSensorDir = "/sys/bus/spi/devices/spi12.0/";
constexpr uint32_t kMinImageQuality = 8;
constexpr int kCancelled = -4;
constexpr int kFailed = -5;

enum class Mode { kStopped, kHome, kEnroll, kAuthenticate, kExit };

class Device {
  public:
    fingerprint_device_t dev = {};

    bool open();
    void close();

    uint64_t pre_enroll();
    int enroll(const hw_auth_token_t* hat, uint32_t gid);
    int post_enroll();
    uint64_t get_authenticator_id();
    int cancel();
    int enumerate();
    int remove(uint32_t gid, uint32_t fid);
    int set_active_group(uint32_t gid, const char* path);
    int authenticate(uint64_t op_id, uint32_t gid);
    int set_notify(fingerprint_notify_t notify);

  private:
    /* worker control */
    void stop();
    void start(Mode m);
    void worker();
    bool cancelled();

    /* sensor */
    int sysfs_write(const char* node, const char* value);
    int wait_irq();
    int wait_wake_up();
    int wait_finger_up();
    int wait_finger_down();
    int capture(bool authenticating);

    void do_enroll();
    void do_authenticate();
    void do_home();

    void notify_error(int error);
    void notify_acquired(int info);

    FpcTa ta_;
    fingerprint_notify_t notify_ = nullptr;
    std::mutex api_lock_;

    std::thread thread_;
    std::mutex wlock_;
    std::condition_variable wcv_;
    Mode requested_ = Mode::kStopped;
    Mode current_ = Mode::kStopped;
    int cancel_pipe_[2] = {-1, -1};

    uint32_t gid_ = 0;
    std::string db_path_;
    hw_auth_token_t enroll_hat_ = {};
    uint64_t op_id_ = 0;
};

Device* of(const fingerprint_device_t* d) {
    return reinterpret_cast<Device*>(const_cast<fingerprint_device_t*>(d));
}

/* ---- worker ---- */

bool Device::cancelled() {
    std::lock_guard<std::mutex> l(wlock_);
    return requested_ != current_;
}

void Device::stop() {
    std::unique_lock<std::mutex> l(wlock_);
    requested_ = Mode::kStopped;
    char c = 1;
    (void)!write(cancel_pipe_[1], &c, 1);
    wcv_.notify_all();
    wcv_.wait(l, [this] { return current_ == Mode::kStopped; });
    /* drain the cancel pipe */
    while (read(cancel_pipe_[0], &c, 1) == 1) {
    }
}

void Device::start(Mode m) {
    std::lock_guard<std::mutex> l(wlock_);
    requested_ = m;
    wcv_.notify_all();
}

void Device::worker() {
    for (;;) {
        Mode m;
        {
            std::unique_lock<std::mutex> l(wlock_);
            current_ = Mode::kStopped;
            wcv_.notify_all();
            wcv_.wait(l, [this] { return requested_ != Mode::kStopped; });
            m = current_ = requested_;
        }
        if (m == Mode::kExit) return;
        switch (m) {
            case Mode::kEnroll:
                do_enroll();
                break;
            case Mode::kAuthenticate:
                do_authenticate();
                break;
            case Mode::kHome:
                do_home();
                break;
            default:
                break;
        }
        /* a finished operation drops back to HOME mode unless a call changed it */
        if (m == Mode::kHome && !cancelled()) usleep(100000);
        std::lock_guard<std::mutex> l(wlock_);
        if (requested_ == m) requested_ = Mode::kHome;
    }
}

/* ---- sensor ---- */

int Device::sysfs_write(const char* node, const char* value) {
    std::string p = std::string(kSensorDir) + node;
    int fd = ::open(p.c_str(), O_WRONLY | O_CLOEXEC);
    if (fd < 0) return -errno;
    ssize_t n = write(fd, value, strlen(value));
    ::close(fd);
    return n == (ssize_t)strlen(value) ? 0 : -EIO;
}

/* 0 on the sensor's interrupt, kCancelled, or kFailed */
int Device::wait_irq() {
    std::string p = std::string(kSensorDir) + "irq";
    for (;;) {
        int fd = ::open(p.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        if (fd < 0) return kFailed;
        char c = 0;
        if (read(fd, &c, 1) != 1) {
            ::close(fd);
            return kFailed;
        }
        if (c == '1') {
            ::close(fd);
            return 0;
        }
        struct pollfd fds[2] = {{fd, POLLPRI | POLLERR, 0}, {cancel_pipe_[0], POLLIN, 0}};
        int r = poll(fds, 2, -1);
        ::close(fd);
        if (r < 0 && errno != EINTR) return kFailed;
        if (fds[1].revents) return kCancelled;
    }
}

int Device::wait_wake_up() {
    if (ta_.wakeup_setup()) return kFailed;
    return wait_irq();
}

int Device::wait_finger_up() {
    for (;;) {
        if (cancelled()) return kCancelled;
        int r = ta_.check_finger_lost();
        if (r == FpcTa::kFingerLost) return 0;
        if (r == FpcTa::kSensorError) {
            r = ta_.check_finger_lost();
            if (r == FpcTa::kFingerLost) return 0;
            if (r == FpcTa::kSensorError) return kFailed;
        }
        usleep(20000);
    }
}

int Device::wait_finger_down() {
    while (!cancelled()) {
        int r = wait_wake_up();
        if (r) return r;
        int q = ta_.wakeup_qualification();
        if (q == FpcTa::kFingerPresent) return 0;
        if (q != 4 && q != FpcTa::kFingerLost) return kFailed;
    }
    return kCancelled;
}

/* a usable image of a new touch: 0, kCancelled or kFailed */
int Device::capture(bool authenticating) {
    int r = wait_finger_up();
    if (r) return r;
    for (;;) {
        r = wait_finger_down();
        if (r) return r;
        int st = ta_.capture_image();
        if (cancelled()) return kCancelled;
        if (st == 0) {
            uint32_t q = 0;
            if (!authenticating || (!ta_.image_quality(&q) && q >= kMinImageQuality)) return 0;
            notify_acquired(FINGERPRINT_ACQUIRED_INSUFFICIENT);
            continue;
        }
        if (st != FpcTa::kTooFast) return kFailed;
        notify_acquired(FINGERPRINT_ACQUIRED_TOO_FAST);
    }
}

void Device::notify_error(int error) {
    if (!notify_) return;
    fingerprint_msg_t msg = {};
    msg.type = FINGERPRINT_ERROR;
    msg.data.error = static_cast<fingerprint_error_t>(error);
    notify_(&msg);
}

void Device::notify_acquired(int info) {
    if (!notify_) return;
    fingerprint_msg_t msg = {};
    msg.type = FINGERPRINT_ACQUIRED;
    msg.data.acquired.acquired_info = static_cast<fingerprint_acquired_info_t>(info);
    notify_(&msg);
}

void Device::do_enroll() {
    int st = ta_.validate_auth_token(reinterpret_cast<const uint8_t*>(&enroll_hat_),
                                     sizeof(enroll_hat_));
    if (st) {
        ALOGE("auth token rejected: %d", st);
        notify_error(st == FpcTa::kStaleChallenge ? FINGERPRINT_ERROR_TIMEOUT
                                                  : FINGERPRINT_ERROR_HW_UNAVAILABLE);
        return;
    }
    if (ta_.begin_enrol()) {
        notify_error(FINGERPRINT_ERROR_HW_UNAVAILABLE);
        return;
    }
    for (;;) {
        int r = capture(false);
        if (r == kCancelled) {
            notify_error(FINGERPRINT_ERROR_CANCELED);
            return;
        }
        if (r) {
            notify_error(FINGERPRINT_ERROR_HW_UNAVAILABLE);
            return;
        }
        FpcTa::EnrolStep step = {};
        st = ta_.enrol(&step);
        if (st) {
            notify_error(step.result == 2 ? FINGERPRINT_ERROR_UNABLE_TO_PROCESS
                                          : FINGERPRINT_ERROR_HW_UNAVAILABLE);
            return;
        }
        switch (step.result) {
            case 0:
                notify_acquired(FINGERPRINT_ACQUIRED_GOOD);
                break;
            case 3:
                notify_acquired(FINGERPRINT_ACQUIRED_IMAGER_DIRTY);
                break;
            case 4:
            case 5:
                notify_acquired(FINGERPRINT_ACQUIRED_PARTIAL);
                break;
            default:
                notify_error(FINGERPRINT_ERROR_UNABLE_TO_PROCESS);
                return;
        }

        fingerprint_msg_t msg = {};
        msg.type = FINGERPRINT_TEMPLATE_ENROLLING;
        msg.data.enroll.finger.gid = gid_;
        if (step.progress > 99) {
            int index = ta_.end_enrol();
            uint32_t fid = 0;
            if (index < 0 || ta_.store_db(db_path_) || ta_.template_id(index, &fid)) {
                notify_error(FINGERPRINT_ERROR_HW_UNAVAILABLE);
                return;
            }
            ALOGI("enrolled fid %u", fid);
            msg.data.enroll.finger.fid = fid;
            msg.data.enroll.samples_remaining = 0;
            if (notify_) notify_(&msg);
            return;
        }
        uint32_t remaining = 0;
        if (ta_.remaining_touches(&remaining)) {
            notify_error(FINGERPRINT_ERROR_HW_UNAVAILABLE);
            return;
        }
        msg.data.enroll.samples_remaining = remaining;
        if (notify_) notify_(&msg);
    }
}

void Device::do_authenticate() {
    uint32_t n = 0;
    std::vector<uint32_t> idx;
    if (ta_.template_count(&n) || (n && ta_.indices(&idx))) {
        notify_error(FINGERPRINT_ERROR_HW_UNAVAILABLE);
        return;
    }
    if (!n) return;
    /* the challenge goes into the token the app mints on a match */
    if (ta_.set_auth_challenge(op_id_) || ta_.begin_identify(idx)) {
        notify_error(FINGERPRINT_ERROR_HW_UNAVAILABLE);
        return;
    }
    for (;;) {
        int r = capture(true);
        if (r) {
            if (r != kCancelled) notify_error(FINGERPRINT_ERROR_HW_UNAVAILABLE);
            break;
        }
        notify_acquired(FINGERPRINT_ACQUIRED_GOOD);
        FpcTa::IdentifyResult id = {};
        if (ta_.identify(&id)) {
            notify_error(FINGERPRINT_ERROR_HW_UNAVAILABLE);
            break;
        }
        fingerprint_msg_t msg = {};
        msg.type = FINGERPRINT_AUTHENTICATED;
        msg.data.authenticated.finger.gid = gid_;
        if (id.result == 1 || id.result == 2) {
            uint32_t fid = 0;
            if (ta_.template_id(id.index, &fid) ||
                ta_.auth_token(reinterpret_cast<uint8_t*>(&msg.data.authenticated.hat),
                               sizeof(hw_auth_token_t))) {
                notify_error(FINGERPRINT_ERROR_HW_UNAVAILABLE);
                break;
            }
            msg.data.authenticated.finger.fid = fid;
            if (notify_) notify_(&msg);
            ta_.end_identify();
            /* the app improved the template with this touch */
            if (id.result == 2) ta_.store_db(db_path_);
            return;
        }
        /* no match: say so and keep trying */
        if (notify_) notify_(&msg);
    }
    ta_.end_identify();
}

void Device::do_home() {
    if (wait_finger_up()) return;
    for (;;) {
        int r = wait_wake_up();
        if (r == kCancelled || cancelled()) return;
        if (r) {
            usleep(100000);
            continue;
        }
        /* a touch that's still there when the sensor wakes is a press */
        if (ta_.check_finger_lost() == FpcTa::kFingerLost) continue;
        sysfs_write("report_home", "down");
        r = wait_finger_up();
        sysfs_write("report_home", "up");
        if (r) return;
    }
}

/* ---- HAL entry points ---- */

bool Device::open() {
    if (pipe2(cancel_pipe_, O_CLOEXEC | O_NONBLOCK)) return false;
    if (!ta_.open()) return false;
    ta_.deep_sleep();
    thread_ = std::thread(&Device::worker, this);
    start(Mode::kHome);
    return true;
}

void Device::close() {
    stop();
    start(Mode::kExit);
    thread_.join();
    ta_.deep_sleep();
    ::close(cancel_pipe_[0]);
    ::close(cancel_pipe_[1]);
}

uint64_t Device::pre_enroll() {
    std::lock_guard<std::mutex> l(api_lock_);
    stop();
    uint64_t ch = 0;
    if (ta_.auth_challenge(&ch)) ch = 0;
    start(Mode::kHome);
    return ch;
}

int Device::enroll(const hw_auth_token_t* hat, uint32_t gid) {
    std::lock_guard<std::mutex> l(api_lock_);
    if (!notify_ || !hat || gid != gid_ || db_path_.empty()) return -EINVAL;
    stop();
    enroll_hat_ = *hat;
    start(Mode::kEnroll);
    return 0;
}

int Device::post_enroll() {
    std::lock_guard<std::mutex> l(api_lock_);
    stop();
    /* a new challenge, so the old token can't enroll again */
    uint64_t ch;
    int st = ta_.auth_challenge(&ch);
    start(Mode::kHome);
    return st ? -EIO : 0;
}

uint64_t Device::get_authenticator_id() {
    std::lock_guard<std::mutex> l(api_lock_);
    Mode m;
    {
        std::lock_guard<std::mutex> wl(wlock_);
        m = current_;
    }
    stop();
    uint64_t id = 0;
    if (ta_.db_id(&id)) id = 0;
    start(m == Mode::kAuthenticate ? Mode::kAuthenticate : Mode::kHome);
    return id;
}

int Device::cancel() {
    std::lock_guard<std::mutex> l(api_lock_);
    Mode m;
    {
        std::lock_guard<std::mutex> wl(wlock_);
        m = current_;
    }
    stop();
    /* enroll reports its own cancel; authenticate is told here */
    if (m == Mode::kAuthenticate) notify_error(FINGERPRINT_ERROR_CANCELED);
    start(Mode::kHome);
    return 0;
}

int Device::enumerate() {
    std::lock_guard<std::mutex> l(api_lock_);
    stop();
    uint32_t n = 0;
    std::vector<uint32_t> idx;
    int st = ta_.template_count(&n);
    if (!st && n) st = ta_.indices(&idx);
    fingerprint_msg_t msg = {};
    msg.type = FINGERPRINT_TEMPLATE_ENUMERATING;
    msg.data.enumerated.finger.gid = gid_;
    if (!st && notify_) {
        /* fid 0 with nothing remaining stands for no templates */
        if (idx.empty()) notify_(&msg);
        for (size_t i = 0; i < idx.size(); i++) {
            uint32_t fid = 0;
            if (ta_.template_id(idx[i], &fid)) continue;
            msg.data.enumerated.finger.fid = fid;
            msg.data.enumerated.remaining_templates = idx.size() - i - 1;
            notify_(&msg);
        }
    }
    start(Mode::kHome);
    return st ? -EIO : 0;
}

int Device::remove(uint32_t gid, uint32_t fid) {
    std::lock_guard<std::mutex> l(api_lock_);
    stop();
    std::vector<std::pair<uint32_t, uint32_t>> gone;  /* index, fid */
    uint32_t n = 0;
    std::vector<uint32_t> idx;
    int st = gid == gid_ ? ta_.template_count(&n) : 0;
    if (!st && n) st = ta_.indices(&idx);
    for (size_t i = 0; !st && i < idx.size(); i++) {
        uint32_t f = 0;
        if (ta_.template_id(idx[i], &f)) continue;
        if (fid == 0 || f == fid) gone.push_back({idx[i], f});
    }
    for (auto& g : gone)
        if (ta_.delete_template(g.first)) st = -EIO;
    if (!gone.empty() && ta_.store_db(db_path_)) st = -EIO;

    if (notify_) {
        fingerprint_msg_t msg = {};
        msg.type = FINGERPRINT_TEMPLATE_REMOVED;
        msg.data.removed.finger.gid = gid;
        if (gone.empty()) {
            msg.data.removed.finger.fid = fid;
            notify_(&msg);
        }
        for (size_t i = 0; i < gone.size(); i++) {
            msg.data.removed.finger.fid = gone[i].second;
            msg.data.removed.remaining_templates = gone.size() - i - 1;
            notify_(&msg);
        }
    }
    start(Mode::kHome);
    return st ? -EIO : 0;
}

int Device::set_active_group(uint32_t gid, const char* path) {
    std::lock_guard<std::mutex> l(api_lock_);
    if (!path) return -EINVAL;
    stop();
    db_path_ = std::string(path) + "/user.db";
    int st = ta_.load_db(db_path_);
    if (st) ALOGE("loading %s: %d", db_path_.c_str(), st);
    st = ta_.set_active_set(gid);
    if (!st) gid_ = gid;
    start(Mode::kHome);
    return st ? -EIO : 0;
}

int Device::authenticate(uint64_t op_id, uint32_t gid) {
    std::lock_guard<std::mutex> l(api_lock_);
    if (!notify_ || gid != gid_) return -EINVAL;
    stop();
    op_id_ = op_id;
    start(Mode::kAuthenticate);
    return 0;
}

int Device::set_notify(fingerprint_notify_t notify) {
    std::lock_guard<std::mutex> l(api_lock_);
    stop();
    notify_ = notify;
    start(Mode::kHome);
    return 0;
}

/* ---- module glue ---- */

int fp_close(hw_device_t* d) {
    Device* dev = reinterpret_cast<Device*>(d);
    dev->close();
    delete dev;
    return 0;
}

uint64_t fp_pre_enroll(fingerprint_device_t* d) { return of(d)->pre_enroll(); }
int fp_enroll(fingerprint_device_t* d, const hw_auth_token_t* hat, uint32_t gid, uint32_t) {
    return of(d)->enroll(hat, gid);
}
int fp_post_enroll(fingerprint_device_t* d) { return of(d)->post_enroll(); }
uint64_t fp_get_authenticator_id(fingerprint_device_t* d) { return of(d)->get_authenticator_id(); }
int fp_cancel(fingerprint_device_t* d) { return of(d)->cancel(); }
int fp_enumerate(fingerprint_device_t* d) { return of(d)->enumerate(); }
int fp_remove(fingerprint_device_t* d, uint32_t gid, uint32_t fid) {
    return of(d)->remove(gid, fid);
}
int fp_set_active_group(fingerprint_device_t* d, uint32_t gid, const char* path) {
    return of(d)->set_active_group(gid, path);
}
int fp_authenticate(fingerprint_device_t* d, uint64_t op_id, uint32_t gid) {
    return of(d)->authenticate(op_id, gid);
}
int fp_set_notify(fingerprint_device_t* d, fingerprint_notify_t notify) {
    return of(d)->set_notify(notify);
}

int fp_open(const hw_module_t* module, const char*, hw_device_t** device) {
    auto* d = new Device();
    if (!d->open()) {
        delete d;
        return -ENODEV;
    }
    fingerprint_device_t& f = d->dev;
    f.common.tag = HARDWARE_DEVICE_TAG;
    f.common.version = FINGERPRINT_MODULE_API_VERSION_2_1;
    f.common.module = const_cast<hw_module_t*>(module);
    f.common.close = fp_close;
    f.pre_enroll = fp_pre_enroll;
    f.enroll = fp_enroll;
    f.post_enroll = fp_post_enroll;
    f.get_authenticator_id = fp_get_authenticator_id;
    f.cancel = fp_cancel;
    f.enumerate = fp_enumerate;
    f.remove = fp_remove;
    f.set_active_group = fp_set_active_group;
    f.authenticate = fp_authenticate;
    f.set_notify = fp_set_notify;
    *device = &f.common;
    return 0;
}

hw_module_methods_t methods = {.open = fp_open};

}  // namespace

extern "C" __attribute__((visibility("default"))) fingerprint_module_t HAL_MODULE_INFO_SYM = {
        .common =
                {
                        .tag = HARDWARE_MODULE_TAG,
                        .module_api_version = FINGERPRINT_MODULE_API_VERSION_2_1,
                        .hal_api_version = HARDWARE_HAL_API_VERSION,
                        .id = FINGERPRINT_HARDWARE_MODULE_ID,
                        .name = "FPC1150 on its TrustZone app",
                        .author = "The LineageOS Project",
                        .methods = &methods,
                },
};
