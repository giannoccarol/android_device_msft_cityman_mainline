/*
 * SPDX-FileCopyrightText: The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 *
 * Requests start at the beginning of the shared buffer with a 32-bit command
 * id; each command has its response window at a fixed offset, and the app
 * writes its status there. Plain values come back in the request itself (at
 * +4 or +8). Bulk data (auth tokens, the key, the template database) goes
 * through separate DMA buffers whose physical address the kernel patches
 * into the request at +4.
 */

#define LOG_TAG "FpcTa"

#include "FpcTa.h"

#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include <log/log.h>

extern "C" {
struct QSEECom_handle {
    unsigned char* ion_sbuffer;
};
struct QSEECom_ion_fd_data {
    int32_t fd;
    uint32_t cmd_buf_offset;
};
struct QSEECom_ion_fd_info {
    struct QSEECom_ion_fd_data data[4];
};
int QSEECom_start_app(struct QSEECom_handle** handle, const char* path, const char* fname,
                      uint32_t sb_size);
int QSEECom_shutdown_app(struct QSEECom_handle** handle);
int QSEECom_send_cmd(struct QSEECom_handle* handle, void* send_buf, uint32_t sbuf_len,
                     void* rcv_buf, uint32_t rbuf_len);
int QSEECom_send_modified_cmd(struct QSEECom_handle* handle, void* send_buf, uint32_t sbuf_len,
                              void* resp_buf, uint32_t rbuf_len,
                              struct QSEECom_ion_fd_info* ifd_data);
}

namespace {

constexpr const char* kFwPath = "/vendor/firmware";
constexpr uint32_t kSbLen = 0x2000;
constexpr uint32_t kReqLen = 0x40;
/* written into a status word before sending: the app didn't answer */
constexpr uint32_t kNoAnswer = 9;
constexpr int kTransportError = -1;

enum : uint32_t {
    CMD_INIT = 0x00,
    CMD_EXIT = 0x01,
    CMD_BEGIN_ENROL = 0x03,
    CMD_ENROL = 0x04,
    CMD_END_ENROL = 0x05,
    CMD_BEGIN_IDENTIFY = 0x07,
    CMD_IDENTIFY = 0x08,
    CMD_END_IDENTIFY = 0x09,
    CMD_CHECK_FINGER_LOST = 0x0b,
    CMD_WAKEUP_SETUP = 0x0c,
    CMD_WAKEUP_QUALIFICATION = 0x0d,
    CMD_LOAD_DB_FILE = 0x0e,
    CMD_STORE_DB_FILE = 0x0f,
    CMD_LOAD_EMPTY_DB = 0x10,
    CMD_LOAD_DB = 0x11,
    CMD_GET_DB_SIZE = 0x12,
    CMD_GET_DB = 0x13,
    CMD_GET_INDICES = 0x14,
    CMD_GET_TEMPLATE_COUNT = 0x15,
    CMD_DELETE_TEMPLATE = 0x16,
    CMD_CAPTURE_IMAGE = 0x1a,
    CMD_GET_STORAGE_TYPE = 0x1c,
    CMD_SET_ACTIVE_SET = 0x1d,
    CMD_GET_TEMPLATE_ID = 0x22,
    CMD_GET_DB_ID = 0x23,
    CMD_GET_AUTH_TOKEN = 0x24,
    CMD_VALIDATE_AUTH_TOKEN = 0x25,
    CMD_GET_AUTH_CHALLENGE = 0x26,
    CMD_SET_AUTH_CHALLENGE = 0x27,
    CMD_SET_AUTH_KEY = 0x28,
    CMD_DEEP_SLEEP = 0x29,
    CMD_GET_REMAINING_TOUCHES = 0x2f,
    CMD_GET_IMAGE_QUALITY = 0x2000,
};

/* kmota: the auth token HMAC key, wrapped for the fingerprint app */
constexpr uint32_t KM_CMD_GET_AUTH_TOKEN_KEY = 0x205;
constexpr uint32_t KM_AUTH_FINGERPRINT = 2;

/* the 3.10 ION ABI of the kernel's /dev/qsee_ion */
struct ion_allocation_data {
    uint64_t len;
    uint64_t align;
    uint32_t heap_id_mask;
    uint32_t flags;
    int32_t handle;
};
struct ion_fd_data {
    int32_t handle;
    int32_t fd;
};
struct ion_handle_data {
    int32_t handle;
};
#define ION_IOC_ALLOC _IOWR('I', 0, struct ion_allocation_data)
#define ION_IOC_FREE _IOWR('I', 1, struct ion_handle_data)
#define ION_IOC_MAP _IOWR('I', 2, struct ion_fd_data)
constexpr uint32_t kQsecomHeap = 1u << 27;

}  // namespace

struct FpcTa::IonBuf {
    int dev = -1;
    int handle = 0;
    int fd = -1;
    uint8_t* virt = nullptr;
    size_t len = 0;
    uint32_t size = 0;

    explicit IonBuf(uint32_t sz) : size(sz) {
        len = (sz + 0xfff) & ~0xfffu;
        dev = ::open("/dev/qsee_ion", O_RDONLY | O_CLOEXEC);
        if (dev < 0) return;
        ion_allocation_data a = {len, 0x1000, kQsecomHeap, 0, 0};
        if (ioctl(dev, ION_IOC_ALLOC, &a) || !a.handle) return;
        handle = a.handle;
        ion_fd_data f = {handle, -1};
        if (ioctl(dev, ION_IOC_MAP, &f)) return;
        fd = f.fd;
        void* p = mmap(nullptr, len, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        if (p != MAP_FAILED) virt = static_cast<uint8_t*>(p);
    }
    ~IonBuf() {
        if (virt) munmap(virt, len);
        if (fd >= 0) close(fd);
        if (handle) {
            ion_handle_data h = {handle};
            ioctl(dev, ION_IOC_FREE, &h);
        }
        if (dev >= 0) close(dev);
    }
    bool ok() const { return virt != nullptr; }
};

FpcTa::~FpcTa() {
    if (handle_) {
        std::lock_guard<std::mutex> l(lock_);
        cmd(CMD_EXIT, 0);
        QSEECom_shutdown_app(&handle_);
    }
}

uint32_t FpcTa::rd32(uint32_t off) const {
    uint32_t v;
    memcpy(&v, sb_ + off, 4);
    return v;
}

void FpcTa::wr32(uint32_t off, uint32_t v) {
    memcpy(sb_ + off, &v, 4);
}

void FpcTa::begin_cmd(uint32_t id) {
    memset(sb_, 0, kSbLen);
    wr32(0, id);
}

int FpcTa::send(uint32_t req_len, uint32_t rsp_off, uint32_t rsp_len, uint32_t status_off) {
    wr32(status_off, kNoAnswer);
    if (QSEECom_send_cmd(handle_, sb_, req_len, sb_ + rsp_off, rsp_len)) {
        ALOGE("command %#x: send failed: %s", rd32(0), strerror(errno));
        return kTransportError;
    }
    return static_cast<int32_t>(rd32(status_off));
}

int FpcTa::cmd(uint32_t id, uint32_t arg) {
    begin_cmd(id);
    wr32(4, arg);
    return send(kReqLen, 0x200, 0x40, 0x204);
}

int FpcTa::get32(uint32_t id, uint32_t* v) {
    begin_cmd(id);
    int st = send(kReqLen, 0x200, 0x40, 0x204);
    *v = rd32(4);
    return st;
}

int FpcTa::get64(uint32_t id, uint64_t* v) {
    begin_cmd(id);
    int st = send(kReqLen, 0x200, 0x40, 0x204);
    memcpy(v, sb_ + 8, 8);
    return st;
}

int FpcTa::set64(uint32_t id, uint64_t v) {
    begin_cmd(id);
    memcpy(sb_ + 8, &v, 8);
    return send(kReqLen, 0x200, 0x40, 0x204);
}

/* data inline in the request; the status comes back right after it */
int FpcTa::data_msg(uint32_t id, const void* buf, uint32_t len) {
    uint32_t req_len = (len + 0x48) & ~0x3fu;
    if (4 * req_len + 4 > kSbLen) return kTransportError;
    begin_cmd(id);
    wr32(4, len);
    memcpy(sb_ + 8, buf, len);
    if (QSEECom_send_cmd(handle_, sb_, req_len, sb_ + 4 * req_len, 4)) return kTransportError;
    return static_cast<int32_t>(rd32(4 * req_len));
}

/* a request whose +4 is the physical address of buf, +8 its size */
int FpcTa::ion_cmd(uint32_t id, IonBuf* buf) {
    begin_cmd(id);
    wr32(8, buf->size);
    wr32(0x44, kNoAnswer);
    QSEECom_ion_fd_info ifd = {};
    ifd.data[0].fd = buf->fd;
    ifd.data[0].cmd_buf_offset = 4;
    if (QSEECom_send_modified_cmd(handle_, sb_, kReqLen, sb_ + 0x40, 0x40, &ifd)) {
        ALOGE("command %#x: send failed: %s", id, strerror(errno));
        return kTransportError;
    }
    return static_cast<int32_t>(rd32(0x44));
}

bool FpcTa::send_auth_key() {
    QSEECom_handle* km = nullptr;
    if (QSEECom_start_app(&km, "/vendor/firmware_mnt/image", "kmota", 0x400)) {
        ALOGE("can't reach kmota for the auth token key");
        return false;
    }
    uint8_t* sb = km->ion_sbuffer;
    memset(sb, 0, 0x400);
    uint32_t req[2] = {KM_CMD_GET_AUTH_TOKEN_KEY, KM_AUTH_FINGERPRINT};
    memcpy(sb, req, sizeof(req));
    std::vector<uint8_t> key;
    if (!QSEECom_send_cmd(km, sb, 0x40, sb + 0x40, 0x3c0)) {
        uint32_t rsp[3];
        memcpy(rsp, sb + 0x40, sizeof(rsp));
        if (rsp[0]) {
            ALOGE("kmota: auth token key: status %d", (int32_t)rsp[0]);
        } else if (rsp[1] > 0x3c0 || rsp[2] > 0x3c0 - rsp[1]) {
            ALOGE("kmota: bad auth token key response");
        } else {
            key.assign(sb + 0x40 + rsp[1], sb + 0x40 + rsp[1] + rsp[2]);
        }
    }
    QSEECom_shutdown_app(&km);
    if (key.empty()) return false;

    IonBuf buf(key.size());
    if (!buf.ok()) return false;
    memcpy(buf.virt, key.data(), key.size());
    int st = ion_cmd(CMD_SET_AUTH_KEY, &buf);
    if (st) ALOGE("setting the auth token key: %d", st);
    return st == 0;
}

bool FpcTa::open() {
    std::lock_guard<std::mutex> l(lock_);
    if (QSEECom_start_app(&handle_, kFwPath, "fingerprints", kSbLen)) {
        ALOGE("can't start the fingerprint app");
        handle_ = nullptr;
        return false;
    }
    sb_ = handle_->ion_sbuffer;

    /* without it the app's tokens wouldn't verify in keymaster */
    if (!send_auth_key()) return false;
    int st = cmd(CMD_INIT, 0);
    if (st) {
        ALOGE("init: %d", st);
        return false;
    }
    st = get32(CMD_GET_STORAGE_TYPE, &storage_type_);
    if (st || storage_type_ > 1) {
        ALOGE("storage type: %d (%u)", st, storage_type_);
        return false;
    }
    ALOGI("fingerprint app ready, %s stores the template database",
          storage_type_ ? "Android" : "the app");
    return true;
}

int FpcTa::wakeup_setup() {
    std::lock_guard<std::mutex> l(lock_);
    return cmd(CMD_WAKEUP_SETUP, 0);
}

int FpcTa::wakeup_qualification() {
    std::lock_guard<std::mutex> l(lock_);
    return cmd(CMD_WAKEUP_QUALIFICATION, 0);
}

int FpcTa::check_finger_lost() {
    std::lock_guard<std::mutex> l(lock_);
    uint32_t v;
    return get32(CMD_CHECK_FINGER_LOST, &v);
}

int FpcTa::capture_image() {
    std::lock_guard<std::mutex> l(lock_);
    return cmd(CMD_CAPTURE_IMAGE, 0);
}

int FpcTa::image_quality(uint32_t* q) {
    std::lock_guard<std::mutex> l(lock_);
    return get32(CMD_GET_IMAGE_QUALITY, q);
}

int FpcTa::deep_sleep() {
    std::lock_guard<std::mutex> l(lock_);
    return cmd(CMD_DEEP_SLEEP, 0);
}

int FpcTa::begin_enrol() {
    std::lock_guard<std::mutex> l(lock_);
    return cmd(CMD_BEGIN_ENROL, 0);
}

int FpcTa::enrol(EnrolStep* out) {
    std::lock_guard<std::mutex> l(lock_);
    begin_cmd(CMD_ENROL);
    wr32(4, 0x24);
    int st = send(kReqLen, 0xc00, 0x40, 0xc2c);
    out->progress = rd32(0xc04);
    out->quality = rd32(0xc08);
    out->result = rd32(0xc0c);
    return st;
}

int FpcTa::end_enrol() {
    std::lock_guard<std::mutex> l(lock_);
    return cmd(CMD_END_ENROL, 0);
}

int FpcTa::remaining_touches(uint32_t* n) {
    std::lock_guard<std::mutex> l(lock_);
    begin_cmd(CMD_GET_REMAINING_TOUCHES);
    int st = send(kReqLen, 0x300, 0x40, 0x308);
    *n = rd32(0x304);
    return st;
}

int FpcTa::begin_identify(const std::vector<uint32_t>& indices) {
    std::lock_guard<std::mutex> l(lock_);
    if (indices.size() > 5) return kTransportError;
    begin_cmd(CMD_BEGIN_IDENTIFY);
    for (size_t i = 0; i < indices.size(); i++) wr32(4 + 4 * i, indices[i]);
    wr32(0x18, indices.size());
    return send(kReqLen, 0x200, 0x40, 0x204);
}

int FpcTa::identify(IdentifyResult* out) {
    std::lock_guard<std::mutex> l(lock_);
    begin_cmd(CMD_IDENTIFY);
    int st = send(kReqLen, 0x600, 0x40, 0x614);
    out->result = rd32(0x604);
    out->index = rd32(0x60c);
    return st;
}

int FpcTa::end_identify() {
    std::lock_guard<std::mutex> l(lock_);
    return cmd(CMD_END_IDENTIFY, 0);
}

int FpcTa::template_count(uint32_t* n) {
    std::lock_guard<std::mutex> l(lock_);
    return get32(CMD_GET_TEMPLATE_COUNT, n);
}

int FpcTa::indices(std::vector<uint32_t>* out) {
    std::lock_guard<std::mutex> l(lock_);
    begin_cmd(CMD_GET_INDICES);
    wr32(8, 5);
    int st = send(kReqLen, 0x800, 0x40, 0x81c);
    if (st) return st;
    uint32_t n = rd32(0x818);
    if (n > 5) return kTransportError;
    out->clear();
    for (uint32_t i = 0; i < n; i++) out->push_back(rd32(0x804 + 4 * i));
    return 0;
}

int FpcTa::template_id(uint32_t index, uint32_t* fid) {
    std::lock_guard<std::mutex> l(lock_);
    begin_cmd(CMD_GET_TEMPLATE_ID);
    wr32(4, index);
    int st = send(kReqLen, 0x200, 0x40, 0x204);
    *fid = rd32(4);
    return st;
}

int FpcTa::delete_template(uint32_t index) {
    std::lock_guard<std::mutex> l(lock_);
    return cmd(CMD_DELETE_TEMPLATE, index);
}

int FpcTa::set_active_set(uint32_t gid) {
    std::lock_guard<std::mutex> l(lock_);
    return cmd(CMD_SET_ACTIVE_SET, gid);
}

int FpcTa::db_id(uint64_t* id) {
    std::lock_guard<std::mutex> l(lock_);
    return get64(CMD_GET_DB_ID, id);
}

int FpcTa::auth_challenge(uint64_t* challenge) {
    std::lock_guard<std::mutex> l(lock_);
    return get64(CMD_GET_AUTH_CHALLENGE, challenge);
}

int FpcTa::set_auth_challenge(uint64_t challenge) {
    std::lock_guard<std::mutex> l(lock_);
    return set64(CMD_SET_AUTH_CHALLENGE, challenge);
}

int FpcTa::validate_auth_token(const uint8_t* hat, size_t len) {
    std::lock_guard<std::mutex> l(lock_);
    IonBuf buf(len);
    if (!buf.ok()) return kTransportError;
    memcpy(buf.virt, hat, len);
    return ion_cmd(CMD_VALIDATE_AUTH_TOKEN, &buf);
}

int FpcTa::auth_token(uint8_t* hat, size_t len) {
    std::lock_guard<std::mutex> l(lock_);
    IonBuf buf(len);
    if (!buf.ok()) return kTransportError;
    int st = ion_cmd(CMD_GET_AUTH_TOKEN, &buf);
    if (!st) memcpy(hat, buf.virt, len);
    return st;
}

int FpcTa::load_db(const std::string& path) {
    std::lock_guard<std::mutex> l(lock_);
    struct stat s;
    if (stat(path.c_str(), &s)) {
        if (errno != ENOENT) return kTransportError;
        s.st_size = 0;
    }
    if (!s.st_size) {
        ALOGI("no template database yet, starting an empty one");
        return cmd(CMD_LOAD_EMPTY_DB, 0);
    }
    if (!storage_type_) return data_msg(CMD_LOAD_DB_FILE, path.c_str(), path.size() + 1);

    IonBuf buf(s.st_size);
    if (!buf.ok()) return kTransportError;
    int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) return kTransportError;
    ssize_t n = read(fd, buf.virt, s.st_size);
    close(fd);
    if (n != s.st_size) return kTransportError;
    return ion_cmd(CMD_LOAD_DB, &buf);
}

/* written next to the database, then renamed over it */
int FpcTa::store_db(const std::string& path) {
    std::lock_guard<std::mutex> l(lock_);
    std::string bak = path + ".bak";
    int st;
    if (!storage_type_) {
        st = data_msg(CMD_STORE_DB_FILE, bak.c_str(), bak.size() + 1);
    } else {
        uint32_t size;
        st = get32(CMD_GET_DB_SIZE, &size);
        if (st) return st;
        IonBuf buf(size);
        if (!buf.ok()) return kTransportError;
        st = ion_cmd(CMD_GET_DB, &buf);
        if (!st) {
            int fd = ::open(bak.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
            bool ok = fd >= 0 && write(fd, buf.virt, size) == (ssize_t)size && !fsync(fd);
            if (fd >= 0) close(fd);
            if (!ok) st = kTransportError;
        }
    }
    if (!st && rename(bak.c_str(), path.c_str())) st = kTransportError;
    if (st) {
        ALOGE("storing the template database: %d", st);
        unlink(bak.c_str());
    }
    return st;
}
