/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * The QSEECom client API the vendor trusted-app clients (keystore, gatekeeper,
 * fingerprint) link against, on top of the mainline kernel's /dev/qseecom
 * (drivers/firmware/qcom/qcom_qsee_legacy.c).
 */

#define LOG_TAG "QSEECom"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <time.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

#include <elf.h>
#include <log/log.h>

#include "qcom_qsee_legacy.h"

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

}  // extern "C"

namespace {

/* ion_sbuffer has to stay first: the clients only know that field. */
struct Handle {
    unsigned char* ion_sbuffer;
    uint32_t sb_len;
    int fd;
    bool listener;
    char name[QSEE_APP_NAME_LEN];
};

struct Buf {
    uint8_t* p = nullptr;
    size_t n = 0;
    size_t cap = 0;
    ~Buf() { free(p); }
    bool append(const uint8_t* d, size_t len) {
        if (n + len > cap) {
            size_t c = cap ? cap : 65536;
            while (c < n + len) c *= 2;
            void* q = realloc(p, c);
            if (!q) return false;
            p = static_cast<uint8_t*>(q);
            cap = c;
        }
        memcpy(p + n, d, len);
        n += len;
        return true;
    }
};

constexpr uint32_t kAlign = 64;

/* Where the vendor clients look, and where this build installs the apps. */
const char* const kSearchPaths[] = {
        "/vendor/firmware_mnt/image",
        "/vendor/firmware",
        "/vendor/etc/firmware",
};


bool read_file(const char* path, Buf* out) {
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return false;
    uint8_t buf[16384];
    ssize_t n;
    while ((n = read(fd, buf, sizeof(buf))) > 0) {
        if (!out->append(buf, n)) {
            n = -1;
            break;
        }
    }
    close(fd);
    return n == 0;
}

/* The .mdt and every .bNN its program headers call for, back to back. */
bool read_image(const char* dir, const char* name, Buf* img, uint32_t* mdt_len) {
    char path[PATH_MAX];
    img->n = 0;
    snprintf(path, sizeof(path), "%s/%s.mdt", dir, name);
    if (!read_file(path, img)) return false;
    if (img->n < sizeof(Elf32_Ehdr)) return false;
    const Elf32_Ehdr* eh = reinterpret_cast<const Elf32_Ehdr*>(img->p);
    if (memcmp(eh->e_ident, ELFMAG, SELFMAG) != 0) return false;
    unsigned int phnum = eh->e_phnum;
    *mdt_len = img->n;
    for (unsigned int i = 0; i < phnum; i++) {
        snprintf(path, sizeof(path), "%s/%s.b%02u", dir, name, i);
        if (!read_file(path, img)) {
            ALOGE("%s is missing", path);
            return false;
        }
    }
    return true;
}

bool find_image(const char* path, const char* name, Buf* img, uint32_t* mdt_len) {
    if (path && read_image(path, name, img, mdt_len)) return true;
    for (const char* p : kSearchPaths)
        if (read_image(p, name, img, mdt_len)) return true;
    return false;
}

int load_cmnlib(int fd) {
    static bool loaded;
    if (loaded) return 0;

    Buf img;
    uint32_t mdt_len;
    if (!find_image(nullptr, "cmnlib", &img, &mdt_len)) {
        ALOGE("cmnlib not found");
        return -1;
    }
    struct qsee_load_image req = {};
    req.data = reinterpret_cast<uintptr_t>(img.p);
    req.mdt_len = mdt_len;
    req.img_len = img.n;
    if (ioctl(fd, QSEE_IOC_LOAD_SERVICES, &req)) {
        ALOGE("loading cmnlib failed: %s", strerror(errno));
        return -1;
    }
    loaded = true;
    return 0;
}

bool in_sb(const Handle* h, const void* p) {
    auto a = reinterpret_cast<uintptr_t>(p);
    auto b = reinterpret_cast<uintptr_t>(h->ion_sbuffer);
    return a >= b && a < b + h->sb_len;
}

uint32_t align_up(uint32_t len) {
    return (len + kAlign - 1) & ~(kAlign - 1);
}

/*
 * Requests and responses may sit in the shared buffer or anywhere else; the
 * latter are bounced through the shared buffer, as the vendor library does.
 */
int send(Handle* h, void* send_buf, uint32_t sbuf_len, void* rcv_buf, uint32_t rbuf_len,
         const QSEECom_ion_fd_info* ifd) {
    if (!h || h->listener || !send_buf || !sbuf_len) {
        errno = EINVAL;
        return -1;
    }

    bool req_in = in_sb(h, send_buf);
    bool rsp_in = !rbuf_len || in_sb(h, rcv_buf);
    struct qsee_send s = {};
    uint32_t req_len = sbuf_len;

    if (req_in) {
        s.req_off = static_cast<unsigned char*>(send_buf) - h->ion_sbuffer;
    } else {
        req_len = align_up(sbuf_len);
        if (req_len > h->sb_len) {
            errno = ENOMEM;
            return -1;
        }
        memcpy(h->ion_sbuffer, send_buf, sbuf_len);
        s.req_off = 0;
    }
    s.req_len = req_len;

    if (rsp_in) {
        s.rsp_off = rbuf_len ? static_cast<unsigned char*>(rcv_buf) - h->ion_sbuffer : 0;
    } else {
        s.rsp_off = align_up(s.req_off + s.req_len);
        if (s.rsp_off > h->sb_len || rbuf_len > h->sb_len - s.rsp_off) {
            errno = ENOMEM;
            return -1;
        }
    }
    s.rsp_len = rbuf_len;

    if (ifd) {
        for (const auto& d : ifd->data) {
            if (d.fd <= 0) continue;
            s.fds[s.nfds].fd = d.fd;
            s.fds[s.nfds].offset = d.cmd_buf_offset;
            s.nfds++;
        }
    }

    if (ioctl(h->fd, QSEE_IOC_SEND, &s)) {
        ALOGE("%s: send failed: %s (req %u+%u, rsp %u+%u, sb %u)", h->name, strerror(errno),
              s.req_off, s.req_len, s.rsp_off, s.rsp_len, h->sb_len);
        return -1;
    }

    if (!rsp_in) {
        memcpy(rcv_buf, h->ion_sbuffer + s.rsp_off, rbuf_len);
    }
    if (!req_in || !rsp_in) memset(h->ion_sbuffer, 0, h->sb_len);
    return 0;
}

Handle* open_client() {
    int fd = open("/dev/qseecom", O_RDWR | O_CLOEXEC);
    if (fd < 0) {
        ALOGE("can't open /dev/qseecom: %s", strerror(errno));
        return nullptr;
    }
    Handle* h = static_cast<Handle*>(calloc(1, sizeof(Handle)));
    if (!h) {
        close(fd);
        return nullptr;
    }
    h->fd = fd;
    return h;
}

void close_client(Handle* h) {
    if (h->ion_sbuffer) munmap(h->ion_sbuffer, h->sb_len);
    close(h->fd);
    free(h);
}

int map_sb(Handle* h, uint32_t len) {
    len = (len + 4095) & ~4095u;
    void* p = mmap(nullptr, len, PROT_READ | PROT_WRITE, MAP_SHARED, h->fd, 0);
    if (p == MAP_FAILED) {
        ALOGE("mmap of the shared buffer failed: %s", strerror(errno));
        return -1;
    }
    h->ion_sbuffer = static_cast<unsigned char*>(p);
    h->sb_len = len;
    return 0;
}

}  // namespace

extern "C" {

int QSEECom_start_app(struct QSEECom_handle** clnt_handle, const char* path, const char* fname,
                      uint32_t sb_size) {
    if (!clnt_handle || !fname || !sb_size) return -1;
    *clnt_handle = nullptr;

    Handle* h = open_client();
    if (!h) return -1;
    strncpy(h->name, fname, sizeof(h->name) - 1);

    struct qsee_load_image req = {};
    strncpy(req.name, fname, sizeof(req.name) - 1);

    /* already loaded: just attach */
    int ret = ioctl(h->fd, QSEE_IOC_LOAD_APP, &req);
    if (ret && errno == ENOENT) {
        Buf img;
        uint32_t mdt_len;
        if (!find_image(path, fname, &img, &mdt_len)) {
            ALOGE("app %s not found", fname);
            close_client(h);
            return -1;
        }
        if (load_cmnlib(h->fd)) {
            close_client(h);
            return -1;
        }
        req.data = reinterpret_cast<uintptr_t>(img.p);
        req.mdt_len = mdt_len;
        req.img_len = img.n;
        ret = ioctl(h->fd, QSEE_IOC_LOAD_APP, &req);
    }
    if (ret) {
        ALOGE("loading app %s failed: %s", fname, strerror(errno));
        close_client(h);
        return -1;
    }

    /*
     * The vendor clients put the response right after the request and give
     * it the length of the whole buffer, so leave room behind it.
     */
    uint32_t len = 2 * ((sb_size + 4095) & ~4095u);
    if (ioctl(h->fd, QSEE_IOC_SET_SB, &len) || map_sb(h, len)) {
        close_client(h);
        return -1;
    }
    ALOGI("app %s, id %u, shared buffer %u bytes", fname, req.app_id, h->sb_len);
    *clnt_handle = reinterpret_cast<QSEECom_handle*>(h);
    return 0;
}

int QSEECom_shutdown_app(struct QSEECom_handle** handle) {
    if (!handle || !*handle) return -1;
    /*
     * Apps stay loaded: other clients share kmota, and this TZ fails to load
     * an app again after shutting it down. A client that starts the app later
     * attaches to the loaded one.
     */
    close_client(reinterpret_cast<Handle*>(*handle));
    *handle = nullptr;
    return 0;
}

int QSEECom_app_load_query(struct QSEECom_handle* handle, char* app_name) {
    (void)handle;
    if (!app_name) return -1;
    Handle* h = open_client();
    if (!h) return -1;
    struct qsee_load_image req = {};
    strncpy(req.name, app_name, sizeof(req.name) - 1);
    int ret = ioctl(h->fd, QSEE_IOC_LOAD_APP, &req);
    close_client(h);
    /* the vendor values: QSEE_APP_ALREADY_LOADED 1, QSEE_APP_NOT_LOADED 0 */
    return ret ? 0 : 1;
}

int QSEECom_send_cmd(struct QSEECom_handle* handle, void* send_buf, uint32_t sbuf_len,
                     void* rcv_buf, uint32_t rbuf_len) {
    return send(reinterpret_cast<Handle*>(handle), send_buf, sbuf_len, rcv_buf, rbuf_len,
                nullptr);
}

int QSEECom_send_modified_cmd(struct QSEECom_handle* handle, void* send_buf, uint32_t sbuf_len,
                              void* resp_buf, uint32_t rbuf_len,
                              struct QSEECom_ion_fd_info* ifd_data) {
    return send(reinterpret_cast<Handle*>(handle), send_buf, sbuf_len, resp_buf, rbuf_len,
                ifd_data);
}

int QSEECom_register_listener(struct QSEECom_handle** handle, uint32_t lstnr_id,
                              uint32_t sb_length, uint32_t flags) {
    (void)flags;
    if (!handle) return -1;
    *handle = nullptr;
    Handle* h = open_client();
    if (!h) return -1;
    h->listener = true;
    snprintf(h->name, sizeof(h->name), "listener %u", lstnr_id);

    struct qsee_listener l = {lstnr_id, sb_length};
    if (ioctl(h->fd, QSEE_IOC_LISTENER_REGISTER, &l) || map_sb(h, sb_length)) {
        ALOGE("registering listener %u failed: %s", lstnr_id, strerror(errno));
        close_client(h);
        return -1;
    }
    *handle = reinterpret_cast<QSEECom_handle*>(h);
    return 0;
}

int QSEECom_unregister_listener(struct QSEECom_handle* handle) {
    if (!handle) return -1;
    close_client(reinterpret_cast<Handle*>(handle));
    return 0;
}

int QSEECom_receive_req(struct QSEECom_handle* handle, void* buf, uint32_t len) {
    Handle* h = reinterpret_cast<Handle*>(handle);
    if (!h || !h->listener) return -1;
    if (ioctl(h->fd, QSEE_IOC_LISTENER_RECV)) return -1;
    if (buf && len && buf != h->ion_sbuffer)
        memcpy(buf, h->ion_sbuffer, len < h->sb_len ? len : h->sb_len);
    return 0;
}

int QSEECom_send_resp(struct QSEECom_handle* handle, void* send_buf, uint32_t len) {
    Handle* h = reinterpret_cast<Handle*>(handle);
    if (!h || !h->listener) return -1;
    if (send_buf && len && send_buf != h->ion_sbuffer)
        memcpy(h->ion_sbuffer, send_buf, len < h->sb_len ? len : h->sb_len);
    return ioctl(h->fd, QSEE_IOC_LISTENER_SEND_RESP) ? -1 : 0;
}

int QSEECom_set_bandwidth(struct QSEECom_handle* handle, bool high) {
    (void)handle;
    (void)high;
    return 0;
}

int QSEECom_scale_bus_bandwidth(struct QSEECom_handle* handle, int mode) {
    (void)handle;
    (void)mode;
    return 0;
}

}  // extern "C"
