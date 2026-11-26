/*
 * SPDX-FileCopyrightText: The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 *
 * The QSEE listener services TrustZone apps use for storage, as the vendor
 * qseecomd provided them: the file system service (listener 10, POSIX-like
 * calls on absolute paths) and the GlobalPlatform file system service
 * (listener 0x7000, whole-file reads and writes). The FPC fingerprint app
 * keeps its template database through them.
 *
 * Paths come from the TrustZone; only those under /data are served.
 */

#define LOG_TAG "qsee_listeners"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <unistd.h>

#include <map>
#include <mutex>
#include <string>
#include <thread>

#include <log/log.h>

extern "C" {
struct QSEECom_handle {
    unsigned char* ion_sbuffer;
};
int QSEECom_register_listener(struct QSEECom_handle** handle, uint32_t lstnr_id,
                              uint32_t sb_length, uint32_t flags);
int QSEECom_receive_req(struct QSEECom_handle* handle, void* buf, uint32_t len);
int QSEECom_send_resp(struct QSEECom_handle* handle, void* send_buf, uint32_t len);
}

namespace {

constexpr uint32_t kFsListener = 10;
constexpr uint32_t kFsBufLen = 0x5000;
constexpr uint32_t kFsMsgLen = 0x4e48;
constexpr uint32_t kFsMaxIo = 20000;
constexpr uint32_t kGpfsListener = 0x7000;
constexpr uint32_t kGpfsBufLen = 0x7e000;
constexpr uint32_t kGpfsMaxIo = 0x7d000;
constexpr mode_t kFileMode = 0700;
constexpr mode_t kDirMode = 0770;
constexpr size_t kPathLen = 256;

/* the TrustZone reads the errno of the last failure with a separate command */
int g_last_errno;

int fail() {
    g_last_errno = errno;
    return -1;
}

bool allowed(const std::string& path) {
    if (path.compare(0, 6, "/data/") || path.find("/../") != std::string::npos ||
        (path.size() >= 3 && !path.compare(path.size() - 3, 3, "/.."))) {
        ALOGW("refusing %s", path.c_str());
        errno = EACCES;
        return false;
    }
    return true;
}

/* a NUL-terminated path from a fixed-size field */
std::string path_at(const uint8_t* req, size_t off) {
    const char* p = reinterpret_cast<const char*>(req + off);
    return std::string(p, strnlen(p, kPathLen));
}

uint32_t rd32(const uint8_t* b, size_t off) {
    uint32_t v;
    memcpy(&v, b + off, 4);
    return v;
}
void wr32(uint8_t* b, size_t off, uint32_t v) { memcpy(b + off, &v, 4); }
void wr64(uint8_t* b, size_t off, uint64_t v) { memcpy(b + off, &v, 8); }

int mkdir_p(const std::string& dir) {
    if (dir.empty() || dir.size() >= kPathLen) {
        errno = EINVAL;
        return -1;
    }
    for (size_t i = 1; i <= dir.size(); i++) {
        if (i != dir.size() && dir[i] != '/') continue;
        std::string part = dir.substr(0, i);
        if (part.empty() || part.back() == '/') continue;
        if (mkdir(part.c_str(), kDirMode) && errno != EEXIST) return -1;
    }
    return 0;
}

int mkdir_parent(const std::string& path) {
    size_t slash = path.rfind('/');
    if (slash == std::string::npos) {
        errno = EINVAL;
        return -1;
    }
    return mkdir_p(path.substr(0, slash + 1));
}

int remove_r(const std::string& path) {
    struct stat st;
    if (lstat(path.c_str(), &st)) return -1;
    if (!S_ISDIR(st.st_mode)) return unlink(path.c_str());
    DIR* d = opendir(path.c_str());
    if (!d) return -1;
    while (struct dirent* e = readdir(d)) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        remove_r(path + (path.back() == '/' ? "" : "/") + e->d_name);
    }
    closedir(d);
    return rmdir(path.c_str());
}

/* fd and DIR* handles given to the TrustZone */
std::map<uint64_t, DIR*> g_dirs;
uint64_t g_next_dir = 1;

/* ---- file system service ---- */

/* the reply's length */
uint32_t fs_handle(const uint8_t* req, uint8_t* rsp) {
    uint32_t cmd = rd32(req, 0);
    wr32(rsp, 0, cmd);
    int32_t ret = -1;
    std::string p;

    switch (cmd) {
        case 0x202: {  // open
            p = path_at(req, 4);
            int flags = rd32(req, 0x104);
            if (!allowed(p) || ((flags & O_CREAT) && mkdir_parent(p))) {
                ret = fail();
                break;
            }
            ret = open(p.c_str(), flags | O_CLOEXEC, kFileMode);
            if (ret < 0) fail();
            break;
        }
        case 0x206:  // creat
            p = path_at(req, 4);
            ret = allowed(p) ? creat(p.c_str(), rd32(req, 0x104) & 0777) : -1;
            if (ret < 0) fail();
            break;
        case 0x207: {  // read: data at +4, result at +0x4e24
            uint32_t n = rd32(req, 8);
            ssize_t r = read(rd32(req, 4), rsp + 4, n < kFsMaxIo ? n : kFsMaxIo);
            if (r < 0) fail();
            wr32(rsp, 0x4e24, r);
            return 0x4e28;
        }
        case 0x208: {  // write: data at +8, count at +0x4e28
            uint32_t n = rd32(req, 0x4e28);
            ret = write(rd32(req, 4), req + 8, n < kFsMaxIo ? n : kFsMaxIo);
            if (ret < 0) fail();
            break;
        }
        case 0x209:
            ret = close(rd32(req, 4));
            if (ret) fail();
            break;
        case 0x20a: {  // lseek
            off_t r = lseek(rd32(req, 4), static_cast<int32_t>(rd32(req, 8)), rd32(req, 0xc));
            ret = r < 0 ? fail() : static_cast<int32_t>(r);
            break;
        }
        case 0x20c:
            p = path_at(req, 4);
            ret = allowed(p) ? unlink(p.c_str()) : -1;
            if (ret) fail();
            break;
        case 0x20d:  // rmdir, recursive
        case 0x213:  // remove
            p = path_at(req, 4);
            ret = allowed(p) ? remove_r(p) : -1;
            if (ret) fail();
            break;
        case 0x20e:  // fstat
        case 0x20f: {  // lstat: a packed 32-bit ARM struct stat64 at +4
            struct stat st;
            int r;
            if (cmd == 0x20e) {
                r = fstat(rd32(req, 4), &st);
            } else {
                p = path_at(req, 4);
                r = allowed(p) ? lstat(p.c_str(), &st) : -1;
            }
            memset(rsp + 4, 0, 0x64);
            if (r) {
                fail();
            } else {
                wr64(rsp, 0x04, st.st_dev);
                wr32(rsp, 0x10, st.st_ino);
                wr32(rsp, 0x14, st.st_mode);
                wr32(rsp, 0x18, st.st_nlink);
                wr32(rsp, 0x1c, st.st_uid);
                wr32(rsp, 0x20, st.st_gid);
                wr64(rsp, 0x24, st.st_rdev);
                wr64(rsp, 0x30, st.st_size);
                wr32(rsp, 0x38, st.st_blksize);
                wr64(rsp, 0x3c, st.st_blocks);
                wr32(rsp, 0x44, st.st_atim.tv_sec);
                wr32(rsp, 0x48, st.st_atim.tv_nsec);
                wr32(rsp, 0x4c, st.st_mtim.tv_sec);
                wr32(rsp, 0x50, st.st_mtim.tv_nsec);
                wr32(rsp, 0x54, st.st_ctim.tv_sec);
                wr32(rsp, 0x58, st.st_ctim.tv_nsec);
                wr64(rsp, 0x5c, st.st_ino);
            }
            wr32(rsp, 0x64, r ? -1 : 0);
            return 0x68;
        }
        case 0x210:  // mkdir -p
            p = path_at(req, 4);
            ret = allowed(p) ? mkdir_p(p) : -1;
            if (ret) fail();
            break;
        case 0x211: {  // testdir
            p = path_at(req, 4);
            struct stat st;
            ret = allowed(p) && !stat(p.c_str(), &st) && S_ISDIR(st.st_mode) ? 0 : -1;
            if (ret) fail();
            break;
        }
        case 0x214:  // chown/chmod a tree: the files are this service's own already
            ret = 0;
            break;
        case 0x216:
            ret = fsync(rd32(req, 4));
            if (ret) fail();
            break;
        case 0x217: {  // rename
            p = path_at(req, 4);
            std::string q = path_at(req, 0x104);
            ret = allowed(p) && allowed(q) ? rename(p.c_str(), q.c_str()) : -1;
            if (ret) fail();
            break;
        }
        case 0x218: {  // free space of a partition named without its '/'
            p = "/" + path_at(req, 4);
            struct statfs s;
            if (statfs(p.c_str(), &s)) {
                fail();
                wr64(rsp, 4, 0);
                wr32(rsp, 0xc, -1);
            } else {
                wr64(rsp, 4, (uint64_t)s.f_bsize * s.f_bavail);
                wr32(rsp, 0xc, 0);
            }
            return 0x10;
        }
        case 0x219: {  // dir_open
            p = path_at(req, 4);
            DIR* d = allowed(p) ? opendir(p.c_str()) : nullptr;
            if (!d) {
                fail();
                wr64(rsp, 4, 0);
                wr32(rsp, 0xc, -3);
            } else {
                g_dirs[g_next_dir] = d;
                wr64(rsp, 4, g_next_dir++);
                wr32(rsp, 0xc, 0);
            }
            return 0x10;
        }
        case 0x21a: {  // dir_read
            uint64_t h;
            memcpy(&h, req + 4, 8);
            auto it = g_dirs.find(h);
            memset(rsp + 4, 0, 0x117);
            if (it == g_dirs.end()) {
                wr32(rsp, 0x117, -2);
                return 0x11b;
            }
            if (struct dirent* e = readdir(it->second)) {
                wr64(rsp, 4, e->d_ino);
                wr64(rsp, 0xc, e->d_off);
                memcpy(rsp + 0x14, &e->d_reclen, 2);
                rsp[0x16] = e->d_type;
                strncpy(reinterpret_cast<char*>(rsp + 0x17), e->d_name, 255);
            }
            return 0x11b;
        }
        case 0x21b: {  // dir_close
            uint64_t h;
            memcpy(&h, req + 4, 8);
            auto it = g_dirs.find(h);
            if (it == g_dirs.end()) {
                ret = -2;
            } else {
                ret = closedir(it->second);
                g_dirs.erase(it);
            }
            break;
        }
        case 0x21c:
            ret = g_last_errno;
            break;
        default:
            /* openat, unlinkat, fcntl, link, telldir and exit: not offered */
            ALOGW("file system: command %#x not supported", cmd);
            errno = ENOSYS;
            fail();
            break;
    }
    if (!p.empty()) ALOGV("fs %#x %s -> %d", cmd, p.c_str(), ret);
    wr32(rsp, 4, ret);
    return 8;
}

void fs_thread(QSEECom_handle* h) {
    static uint8_t req[kFsMsgLen], rsp[kFsMsgLen];
    for (;;) {
        if (QSEECom_receive_req(h, req, sizeof(req))) {
            if (errno == EINTR) continue;
            ALOGE("file system: receive failed: %s", strerror(errno));
            return;
        }
        memset(rsp, 0, sizeof(rsp));
        uint32_t len = fs_handle(req, rsp);
        QSEECom_send_resp(h, rsp, len);
    }
}

/* ---- GP file system service: in place in the shared buffer ---- */

uint32_t gpfs_handle(uint8_t* b) {
    uint32_t cmd = rd32(b, 0);
    std::string p = path_at(b, 4);
    int32_t off = rd32(b, 0x104);
    uint32_t size = rd32(b, 0x108);
    if (size > kGpfsMaxIo) size = kGpfsMaxIo;

    if (cmd == 2) {  // remove
        int r = allowed(p) ? remove_r(p) : -1;
        wr32(b, 4, r ? errno : 0);
        return 8;
    }
    if (cmd > 1) {
        wr32(b, 4, -1);
        return 8;
    }

    bool wr = cmd == 1;
    uint32_t done = 0;
    int err = 0;
    int fd = -1;
    if (!allowed(p) || (wr && mkdir_parent(p)) ||
        (fd = open(p.c_str(), (wr ? O_RDWR | O_CREAT | O_SYNC : O_RDONLY) | O_CLOEXEC,
                   kFileMode)) < 0 ||
        (off > 0 && lseek(fd, off, SEEK_SET) < 0)) {
        err = errno;
    } else {
        /* the write data sits at +0x10c, read data goes to +0x0c */
        uint8_t* data = b + (wr ? 0x10c : 0xc);
        while (done < size) {
            ssize_t n = wr ? write(fd, data + done, size - done) : read(fd, data + done, size - done);
            if (n <= 0) {
                if (n < 0) err = errno;
                break;
            }
            done += n;
        }
    }
    if (fd >= 0 && close(fd) && !err) err = errno;
    if (err) g_last_errno = err;
    ALOGV("gpfs %s %s: %u bytes, errno %d", wr ? "write" : "read", p.c_str(), done, err);
    wr32(b, 4, err);
    wr32(b, 8, err ? 0 : done);
    return wr ? 0xc : 0xc + kGpfsMaxIo;
}

void gpfs_thread(QSEECom_handle* h) {
    for (;;) {
        if (QSEECom_receive_req(h, h->ion_sbuffer, kGpfsBufLen)) {
            if (errno == EINTR) continue;
            ALOGE("GP file system: receive failed: %s", strerror(errno));
            return;
        }
        uint32_t len = gpfs_handle(h->ion_sbuffer);
        QSEECom_send_resp(h, h->ion_sbuffer, len);
    }
}

}  // namespace

int main() {
    umask(007);
    QSEECom_handle *fs = nullptr, *gpfs = nullptr;
    if (QSEECom_register_listener(&fs, kFsListener, kFsBufLen, 0) ||
        QSEECom_register_listener(&gpfs, kGpfsListener, kGpfsBufLen, 0)) {
        ALOGE("can't register the listeners");
        return 1;
    }
    ALOGI("file system and GP file system services up");
    std::thread t1(fs_thread, fs), t2(gpfs_thread, gpfs);
    t1.join();
    t2.join();
    return 1;
}
