/*
 * SPDX-FileCopyrightText: The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 *
 * keymaster1 device on the keymaster in the kmota TrustZone app (MSM8994).
 *
 * Requests are packed little-endian structures built at the start of one
 * shared buffer, with the response right behind them. Key parameters travel
 * as 12-byte entries (tag, then the value or the offset and length of a blob
 * stored after the entries). The app handles keys and operations; this side
 * converts formats it doesn't: EC private keys from PKCS#8 on import, RSA and
 * EC public keys to X.509 on export, and ECDSA signatures between DER and the
 * app's raw form.
 */

#define LOG_TAG "QseeKeymaster"

#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <map>
#include <mutex>
#include <vector>

#include <cutils/properties.h>
#include <hardware/hardware.h>
#include <hardware/keymaster1.h>
#include <log/log.h>

#include <openssl/bn.h>
#include <openssl/bytestring.h>
#include <openssl/ec.h>
#include <openssl/ec_key.h>
#include <openssl/ecdsa.h>
#include <openssl/evp.h>
#include <openssl/mem.h>
#include <openssl/rsa.h>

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

enum : uint32_t {
    CMD_GET_ALGORITHMS = 0x101,
    CMD_GET_BLOCK_MODES = 0x102,
    CMD_GET_PADDING_MODES = 0x103,
    CMD_GET_DIGESTS = 0x104,
    CMD_GET_IMPORT_FORMATS = 0x105,
    CMD_GET_EXPORT_FORMATS = 0x106,
    CMD_GENERATE_KEY = 0x108,
    CMD_GET_KEY_CHARACTERISTICS = 0x109,
    CMD_IMPORT_KEY = 0x10b,
    CMD_EXPORT_KEY = 0x10c,
    CMD_DELETE_KEY = 0x10d,
    CMD_DELETE_ALL_KEYS = 0x10e,
    CMD_BEGIN = 0x10f,
    CMD_UPDATE = 0x111,
    CMD_FINISH = 0x112,
    CMD_ABORT = 0x113,
    CMD_GET_VERSION = 0x200,
};

constexpr uint32_t kSbLen = 0xa000;
constexpr uint32_t kMaxChunk = 0x4000;
constexpr size_t kEntryLen = 12;

/* key algorithm as the app reports it in begin */
constexpr uint32_t kAlgEc = KM_ALGORITHM_EC;

struct Device {
    keymaster1_device_t km;
    QSEECom_handle* handle;
    uint32_t ta_major;
    uint32_t ta_minor;
    std::mutex lock;
    /* EC operations: the signature formats differ on each side */
    std::map<keymaster_operation_handle_t, keymaster_purpose_t> ec_ops;
};

Device* dev_of(const keymaster1_device_t* km) {
    return reinterpret_cast<Device*>(const_cast<keymaster1_device_t*>(km));
}

/* A request under construction, and its response once sent. */
class Msg {
  public:
    explicit Msg(Device* d) : d_(d), sb_(d->handle->ion_sbuffer) { memset(sb_, 0, kSbLen); }

    uint8_t* req() { return sb_; }
    uint32_t len() const { return len_; }

    void put32(uint32_t off, uint32_t v) { memcpy(sb_ + off, &v, 4); }
    void put64(uint32_t off, uint64_t v) { memcpy(sb_ + off, &v, 8); }
    uint32_t get32(uint32_t off) const {
        uint32_t v;
        memcpy(&v, rsp_ + off, 4);
        return v;
    }
    uint64_t get64(uint32_t off) const {
        uint64_t v;
        memcpy(&v, rsp_ + off, 8);
        return v;
    }

    /* the fixed header is hdr bytes; everything appended goes after it */
    void header(uint32_t hdr) { len_ = hdr; }
    bool append(const void* data, size_t n) {
        if (n > kSbLen - len_) return false;
        if (n) memcpy(sb_ + len_, data, n);
        len_ += n;
        return true;
    }
    /* writes into the response area before the call (output offset, capacity) */
    void preseed(uint32_t off, uint32_t v) { memcpy(sb_ + len_ + off, &v, 4); }

    /* params at the current end; returns false if they don't fit or are malformed */
    bool append_params(const keymaster_key_param_set_t* set, uint32_t* count);

    keymaster_error_t send() {
        rsp_off_ = len_;
        rsp_ = sb_ + rsp_off_;
        if (QSEECom_send_cmd(d_->handle, sb_, len_, rsp_, kSbLen - rsp_off_)) {
            ALOGE("command %#x: send failed: %s", get_req32(0), strerror(errno));
            return KM_ERROR_SECURE_HW_COMMUNICATION_FAILED;
        }
        return static_cast<keymaster_error_t>(static_cast<int32_t>(get32(0)));
    }

    /* data the response points at, checked against the buffer */
    const uint8_t* rsp_data(uint32_t off, uint32_t n) const {
        if (off > kSbLen - rsp_off_ || n > kSbLen - rsp_off_ - off) return nullptr;
        return rsp_ + off;
    }
    uint32_t rsp_room() const { return kSbLen - rsp_off_; }

  private:
    uint32_t get_req32(uint32_t off) const {
        uint32_t v;
        memcpy(&v, sb_ + off, 4);
        return v;
    }

    Device* d_;
    uint8_t* sb_;
    uint8_t* rsp_ = nullptr;
    uint32_t rsp_off_ = 0;
    uint32_t len_ = 0;
};

bool Msg::append_params(const keymaster_key_param_set_t* set, uint32_t* count) {
    size_t n = set ? set->length : 0;
    *count = n;
    if (!n) return true;
    if (n > (kSbLen - len_) / kEntryLen) return false;

    uint32_t start = len_;
    uint32_t blob_off = n * kEntryLen;  /* from the start of the entries */
    len_ += n * kEntryLen;
    for (size_t i = 0; i < n; i++) {
        const keymaster_key_param_t& p = set->params[i];
        uint8_t* e = sb_ + start + i * kEntryLen;
        uint32_t tag = p.tag;
        switch (keymaster_tag_get_type(p.tag)) {
            case KM_ENUM:
            case KM_ENUM_REP:
            case KM_UINT:
            case KM_UINT_REP:
                memcpy(e, &tag, 4);
                memcpy(e + 4, &p.integer, 4);
                break;
            case KM_ULONG:
            case KM_DATE:
            case KM_ULONG_REP:
                memcpy(e, &tag, 4);
                memcpy(e + 4, &p.long_integer, 8);
                break;
            case KM_BOOL:
                memcpy(e, &tag, 4);
                e[4] = p.boolean ? 1 : 0;
                break;
            case KM_BIGNUM:
            case KM_BYTES: {
                uint32_t blen = p.blob.data_length;
                memcpy(e, &tag, 4);
                memcpy(e + 4, &blob_off, 4);
                memcpy(e + 8, &blen, 4);
                if (!append(p.blob.data, blen)) return false;
                blob_off += blen;
                break;
            }
            default:
                ALOGE("can't serialize tag %#x", p.tag);
                return false;
        }
    }
    return true;
}

/* entries the app returns: bytes is the list length in bytes */
keymaster_error_t parse_params(const uint8_t* entries, uint32_t count, uint32_t room,
                               keymaster_key_param_set_t* out, bool drop_false_bools) {
    out->params = nullptr;
    out->length = 0;
    if (!count) return KM_ERROR_OK;
    if (count > room / kEntryLen) return KM_ERROR_INVALID_ARGUMENT;

    auto* params = static_cast<keymaster_key_param_t*>(calloc(count, sizeof(keymaster_key_param_t)));
    if (!params) return KM_ERROR_MEMORY_ALLOCATION_FAILED;
    size_t n = 0;
    for (uint32_t i = 0; i < count; i++) {
        const uint8_t* e = entries + i * kEntryLen;
        keymaster_key_param_t& p = params[n];
        uint32_t tag;
        memcpy(&tag, e, 4);
        p.tag = static_cast<keymaster_tag_t>(tag);
        switch (keymaster_tag_get_type(p.tag)) {
            case KM_ENUM:
            case KM_ENUM_REP:
            case KM_UINT:
            case KM_UINT_REP:
                memcpy(&p.integer, e + 4, 4);
                break;
            case KM_ULONG:
            case KM_DATE:
            case KM_ULONG_REP:
                memcpy(&p.long_integer, e + 4, 8);
                break;
            case KM_BOOL:
                p.boolean = e[4] != 0;
                /* presence means true to the framework; the app lists some as false */
                if (!p.boolean && drop_false_bools) continue;
                break;
            case KM_BIGNUM:
            case KM_BYTES: {
                uint32_t off, len;
                memcpy(&off, e + 4, 4);
                memcpy(&len, e + 8, 4);
                if (off > room || len > room - off) {
                    keymaster_free_param_values(params, n);
                    free(params);
                    return KM_ERROR_INVALID_ARGUMENT;
                }
                auto* data = static_cast<uint8_t*>(malloc(len ? len : 1));
                if (!data) {
                    keymaster_free_param_values(params, n);
                    free(params);
                    return KM_ERROR_MEMORY_ALLOCATION_FAILED;
                }
                memcpy(data, entries + off, len);
                p.blob.data = data;
                p.blob.data_length = len;
                break;
            }
            default:
                /* the app's list has nothing else; skip what can't be represented */
                continue;
        }
        n++;
    }
    out->params = params;
    out->length = n;
    return KM_ERROR_OK;
}

const keymaster_key_param_t* find_param(const keymaster_key_param_set_t* set,
                                        keymaster_tag_t tag) {
    for (size_t i = 0; set && i < set->length; i++)
        if (set->params[i].tag == tag) return &set->params[i];
    return nullptr;
}

/*
 * Characteristics as the framework expects them: the app drops the caller's
 * creation time and MIN_MAC_LENGTH; give them back as software-enforced.
 */
void fix_characteristics(keymaster_key_characteristics_t* c,
                         const keymaster_key_param_set_t* gen_params) {
    if (!gen_params) return;
    std::vector<keymaster_key_param_t> extra;
    const keymaster_key_param_t* p = find_param(gen_params, KM_TAG_CREATION_DATETIME);
    for (size_t i = 0; p && i < c->sw_enforced.length; i++) {
        if (c->sw_enforced.params[i].tag == KM_TAG_CREATION_DATETIME) {
            c->sw_enforced.params[i].date_time = p->date_time;
            p = nullptr;
        }
    }
    if (p) extra.push_back(*p);
    p = find_param(gen_params, KM_TAG_MIN_MAC_LENGTH);
    if (p && !find_param(&c->hw_enforced, KM_TAG_MIN_MAC_LENGTH)) extra.push_back(*p);
    if (extra.empty()) return;

    size_t n = c->sw_enforced.length;
    auto* np = static_cast<keymaster_key_param_t*>(
            realloc(c->sw_enforced.params, (n + extra.size()) * sizeof(keymaster_key_param_t)));
    if (!np) return;
    for (const auto& e : extra) np[n++] = e;
    c->sw_enforced.params = np;
    c->sw_enforced.length = n;
}

/* the response header of generate/import: blob, then hw and sw lists */
keymaster_error_t key_response(Msg& m, uint32_t base, keymaster_key_blob_t* key_blob,
                               keymaster_key_characteristics_t** characteristics,
                               const keymaster_key_param_set_t* gen_params) {
    if (key_blob) {
        uint32_t off = m.get32(base + 0), len = m.get32(base + 4);
        const uint8_t* b = m.rsp_data(off, len);
        if (!b || !len) return KM_ERROR_INVALID_KEY_BLOB;
        auto* copy = static_cast<uint8_t*>(malloc(len));
        if (!copy) return KM_ERROR_MEMORY_ALLOCATION_FAILED;
        memcpy(copy, b, len);
        key_blob->key_material = copy;
        key_blob->key_material_size = len;
    }
    if (!characteristics) return KM_ERROR_OK;

    auto* c = static_cast<keymaster_key_characteristics_t*>(calloc(1, sizeof(keymaster_key_characteristics_t)));
    if (!c) return KM_ERROR_MEMORY_ALLOCATION_FAILED;
    uint32_t hw = base + (key_blob ? 8 : 0);
    for (int list = 0; list < 2; list++) {
        uint32_t off = m.get32(hw + list * 8), bytes = m.get32(hw + list * 8 + 4);
        const uint8_t* e = m.rsp_data(off, bytes);
        keymaster_error_t err = e ? parse_params(e, bytes / kEntryLen, m.rsp_room() - off,
                                                 list ? &c->sw_enforced : &c->hw_enforced, true)
                                  : KM_ERROR_INVALID_ARGUMENT;
        if (err) {
            keymaster_free_characteristics(c);
            free(c);
            return err;
        }
    }
    fix_characteristics(c, gen_params);
    *characteristics = c;
    return KM_ERROR_OK;
}

template <typename T>
keymaster_error_t get_list(const keymaster1_device_t* km, uint32_t cmd, uint32_t alg,
                           uint32_t purpose, bool with_purpose, T** out, size_t* count) {
    if (!out || !count) return KM_ERROR_OUTPUT_PARAMETER_NULL;
    *out = nullptr;
    *count = 0;
    Device* d = dev_of(km);
    std::lock_guard<std::mutex> l(d->lock);
    Msg m(d);
    m.put32(0, cmd);
    if (cmd == CMD_GET_ALGORITHMS) {
        m.header(0x40);
    } else {
        m.put32(4, alg);
        if (with_purpose) m.put32(8, purpose);
        m.header(with_purpose ? 12 : 8);
    }
    keymaster_error_t err = m.send();
    if (err) return err;
    uint32_t bytes = m.get32(4);
    const uint8_t* v = m.rsp_data(8, bytes);
    if (!v) return KM_ERROR_INVALID_ARGUMENT;
    size_t n = bytes / 4;
    if (!n) return KM_ERROR_OK;
    *out = static_cast<T*>(malloc(n * sizeof(T)));
    if (!*out) return KM_ERROR_MEMORY_ALLOCATION_FAILED;
    for (size_t i = 0; i < n; i++) {
        uint32_t x;
        memcpy(&x, v + i * 4, 4);
        (*out)[i] = static_cast<T>(x);
    }
    *count = n;
    return KM_ERROR_OK;
}

keymaster_error_t get_supported_algorithms(const keymaster1_device_t* km,
                                           keymaster_algorithm_t** algs, size_t* n) {
    return get_list(km, CMD_GET_ALGORITHMS, 0, 0, false, algs, n);
}

keymaster_error_t get_supported_block_modes(const keymaster1_device_t* km,
                                            keymaster_algorithm_t alg, keymaster_purpose_t purpose,
                                            keymaster_block_mode_t** modes, size_t* n) {
    return get_list(km, CMD_GET_BLOCK_MODES, alg, purpose, true, modes, n);
}

keymaster_error_t get_supported_padding_modes(const keymaster1_device_t* km,
                                              keymaster_algorithm_t alg,
                                              keymaster_purpose_t purpose,
                                              keymaster_padding_t** modes, size_t* n) {
    return get_list(km, CMD_GET_PADDING_MODES, alg, purpose, true, modes, n);
}

keymaster_error_t get_supported_digests(const keymaster1_device_t* km, keymaster_algorithm_t alg,
                                        keymaster_purpose_t purpose, keymaster_digest_t** digests,
                                        size_t* n) {
    return get_list(km, CMD_GET_DIGESTS, alg, purpose, true, digests, n);
}

keymaster_error_t get_supported_import_formats(const keymaster1_device_t* km,
                                               keymaster_algorithm_t alg,
                                               keymaster_key_format_t** formats, size_t* n) {
    return get_list(km, CMD_GET_IMPORT_FORMATS, alg, 0, false, formats, n);
}

keymaster_error_t get_supported_export_formats(const keymaster1_device_t* km,
                                               keymaster_algorithm_t alg,
                                               keymaster_key_format_t** formats, size_t* n) {
    return get_list(km, CMD_GET_EXPORT_FORMATS, alg, 0, false, formats, n);
}

keymaster_error_t add_rng_entropy(const keymaster1_device_t*, const uint8_t*, size_t) {
    /* the app has no entropy command; it seeds itself */
    return KM_ERROR_OK;
}

keymaster_error_t generate_key(const keymaster1_device_t* km,
                               const keymaster_key_param_set_t* params,
                               keymaster_key_blob_t* key_blob,
                               keymaster_key_characteristics_t** characteristics) {
    if (!params || !key_blob) return KM_ERROR_UNEXPECTED_NULL_POINTER;
    Device* d = dev_of(km);
    std::lock_guard<std::mutex> l(d->lock);
    Msg m(d);
    m.put32(0, CMD_GENERATE_KEY);
    m.put32(4, 0xc);
    m.header(0xc);
    uint32_t n;
    if (!m.append_params(params, &n)) return KM_ERROR_INVALID_ARGUMENT;
    m.put32(8, n);
    keymaster_error_t err = m.send();
    if (err) return err;
    return key_response(m, 8, key_blob, characteristics, params);
}

/*
 * Blob, client id and app data appended in that order: the blob's offset and
 * length words at w, the other two pairs from ew.
 */
bool put_key_refs(Msg& m, uint32_t w, uint32_t ew, const keymaster_key_blob_t* key,
                  const keymaster_blob_t* client_id, const keymaster_blob_t* app_data) {
    m.put32(w, m.len());
    m.put32(w + 4, key->key_material_size);
    if (!m.append(key->key_material, key->key_material_size)) return false;
    const keymaster_blob_t* extra[] = {client_id, app_data};
    for (int i = 0; i < 2; i++) {
        const keymaster_blob_t* b = extra[i];
        if (b && b->data && b->data_length) {
            m.put32(ew + i * 8, m.len());
            m.put32(ew + i * 8 + 4, b->data_length);
            if (!m.append(b->data, b->data_length)) return false;
        }
    }
    return true;
}

keymaster_error_t get_key_characteristics(const keymaster1_device_t* km,
                                          const keymaster_key_blob_t* key,
                                          const keymaster_blob_t* client_id,
                                          const keymaster_blob_t* app_data,
                                          keymaster_key_characteristics_t** characteristics) {
    if (!key || !key->key_material) return KM_ERROR_UNEXPECTED_NULL_POINTER;
    if (!characteristics) return KM_ERROR_OUTPUT_PARAMETER_NULL;
    Device* d = dev_of(km);
    std::lock_guard<std::mutex> l(d->lock);
    Msg m(d);
    m.put32(0, CMD_GET_KEY_CHARACTERISTICS);
    m.header(0x1c);
    if (!put_key_refs(m, 4, 0xc, key, client_id, app_data)) return KM_ERROR_INVALID_ARGUMENT;
    keymaster_error_t err = m.send();
    if (err) return err;
    return key_response(m, 8, nullptr, characteristics, nullptr);
}

int curve_nid(size_t field_bytes) {
    switch (field_bytes) {
        case 28: return NID_secp224r1;
        case 32: return NID_X9_62_prime256v1;
        case 48: return NID_secp384r1;
        case 66: return NID_secp521r1;
    }
    return NID_undef;
}

uint32_t curve_bits(size_t field_bytes) {
    return field_bytes == 66 ? 521 : field_bytes * 8;
}

/* PKCS#8 EC private key -> {key size, d, x, y}, each padded to the field size */
keymaster_error_t ec_import_struct(const keymaster_blob_t* key_data, std::vector<uint8_t>* out) {
    CBS cbs;
    CBS_init(&cbs, key_data->data, key_data->data_length);
    bssl::UniquePtr<EVP_PKEY> pkey(EVP_parse_private_key(&cbs));
    if (!pkey || CBS_len(&cbs) || EVP_PKEY_id(pkey.get()) != EVP_PKEY_EC)
        return KM_ERROR_INVALID_KEY_BLOB;
    const EC_KEY* ec = EVP_PKEY_get0_EC_KEY(pkey.get());
    const EC_GROUP* group = EC_KEY_get0_group(ec);
    size_t L = (EC_GROUP_get_degree(group) + 7) / 8;
    if (curve_nid(L) == NID_undef) return KM_ERROR_UNSUPPORTED_EC_CURVE;

    bssl::UniquePtr<BIGNUM> x(BN_new()), y(BN_new());
    if (!x || !y ||
        !EC_POINT_get_affine_coordinates_GFp(group, EC_KEY_get0_public_key(ec), x.get(), y.get(),
                                             nullptr))
        return KM_ERROR_INVALID_KEY_BLOB;

    out->assign(0x1c + 3 * L, 0);
    uint32_t hdr[7] = {curve_bits(L), 0x1c, (uint32_t)L, (uint32_t)(0x1c + L), (uint32_t)L,
                       (uint32_t)(0x1c + 2 * L), (uint32_t)L};
    memcpy(out->data(), hdr, sizeof(hdr));
    if (!BN_bn2bin_padded(out->data() + 0x1c, L, EC_KEY_get0_private_key(ec)) ||
        !BN_bn2bin_padded(out->data() + 0x1c + L, L, x.get()) ||
        !BN_bn2bin_padded(out->data() + 0x1c + 2 * L, L, y.get()))
        return KM_ERROR_INVALID_KEY_BLOB;
    return KM_ERROR_OK;
}

keymaster_error_t import_key(const keymaster1_device_t* km,
                             const keymaster_key_param_set_t* params,
                             keymaster_key_format_t key_format, const keymaster_blob_t* key_data,
                             keymaster_key_blob_t* key_blob,
                             keymaster_key_characteristics_t** characteristics) {
    if (!params || !key_data || !key_data->data || !key_blob)
        return KM_ERROR_UNEXPECTED_NULL_POINTER;
    Device* d = dev_of(km);
    const keymaster_key_param_t* alg = find_param(params, KM_TAG_ALGORITHM);
    if (!alg) return KM_ERROR_INVALID_KEY_BLOB;

    std::vector<uint8_t> material(key_data->data, key_data->data + key_data->data_length);
    if (alg->enumerated == KM_ALGORITHM_EC) {
        if (!d->ta_major || d->ta_minor < 2) return KM_ERROR_UNSUPPORTED_ALGORITHM;
        keymaster_error_t err = ec_import_struct(key_data, &material);
        if (err) return err;
    }

    std::lock_guard<std::mutex> l(d->lock);
    Msg m(d);
    m.put32(0, CMD_IMPORT_KEY);
    m.put32(4, key_format);
    m.put32(8, 0x18);
    m.header(0x18);
    uint32_t n;
    if (!m.append_params(params, &n)) return KM_ERROR_INVALID_ARGUMENT;
    m.put32(0xc, n);
    m.put32(0x10, m.len());
    m.put32(0x14, material.size());
    if (!m.append(material.data(), material.size())) return KM_ERROR_INVALID_ARGUMENT;
    keymaster_error_t err = m.send();
    if (err) return err;
    return key_response(m, 8, key_blob, characteristics, params);
}

bssl::UniquePtr<BIGNUM> bn(const uint8_t* p, size_t n) {
    return bssl::UniquePtr<BIGNUM>(BN_bin2bn(p, n, nullptr));
}

keymaster_error_t spki(EVP_PKEY* pkey, keymaster_blob_t* out) {
    uint8_t* der = nullptr;
    int len = i2d_PUBKEY(pkey, &der);
    if (len <= 0) return KM_ERROR_INVALID_KEY_BLOB;
    /* the caller frees with free() */
    auto* copy = static_cast<uint8_t*>(malloc(len));
    if (!copy) {
        OPENSSL_free(der);
        return KM_ERROR_MEMORY_ALLOCATION_FAILED;
    }
    memcpy(copy, der, len);
    OPENSSL_free(der);
    out->data = copy;
    out->data_length = len;
    return KM_ERROR_OK;
}

keymaster_error_t export_key(const keymaster1_device_t* km, keymaster_key_format_t format,
                             const keymaster_key_blob_t* key, const keymaster_blob_t* client_id,
                             const keymaster_blob_t* app_data, keymaster_blob_t* export_data) {
    if (!key || !key->key_material) return KM_ERROR_UNEXPECTED_NULL_POINTER;
    if (!export_data) return KM_ERROR_OUTPUT_PARAMETER_NULL;
    if (format != KM_KEY_FORMAT_X509) return KM_ERROR_UNSUPPORTED_KEY_FORMAT;
    Device* d = dev_of(km);
    std::lock_guard<std::mutex> l(d->lock);
    Msg m(d);
    m.put32(0, CMD_EXPORT_KEY);
    m.put32(0xc, format);
    m.header(0x20);
    if (!put_key_refs(m, 4, 0x10, key, client_id, app_data)) return KM_ERROR_INVALID_ARGUMENT;
    m.preseed(0xc, 0x14);
    m.preseed(0x10, 0x9fec - m.len());
    keymaster_error_t err = m.send();
    if (err) return err;

    uint32_t alg = m.get32(8), off = m.get32(0xc), len = m.get32(0x10);
    const uint8_t* k = m.rsp_data(off, len);
    if (!k) return KM_ERROR_INVALID_KEY_BLOB;
    auto field = [&](uint32_t w, size_t* n) -> const uint8_t* {
        uint32_t fo, fl;
        memcpy(&fo, k + w, 4);
        memcpy(&fl, k + w + 4, 4);
        if (!fl || fo > len || fl > len - fo) return nullptr;
        *n = fl;
        return k + fo;
    };

    bssl::UniquePtr<EVP_PKEY> pkey(EVP_PKEY_new());
    if (!pkey) return KM_ERROR_MEMORY_ALLOCATION_FAILED;
    if (alg == KM_ALGORITHM_RSA) {
        size_t nl, el;
        const uint8_t *np, *ep;
        if (len <= 0x18 || !(np = field(0, &nl)) || !(ep = field(8, &el)))
            return KM_ERROR_KEY_EXPORT_OPTIONS_INVALID;
        bssl::UniquePtr<RSA> rsa(RSA_new());
        auto nb = bn(np, nl), eb = bn(ep, el);
        if (!rsa || !nb || !eb || !RSA_set0_key(rsa.get(), nb.get(), eb.get(), nullptr))
            return KM_ERROR_KEY_EXPORT_OPTIONS_INVALID;
        nb.release();
        eb.release();
        if (!EVP_PKEY_assign_RSA(pkey.get(), rsa.release())) return KM_ERROR_INVALID_KEY_BLOB;
    } else if (alg == KM_ALGORITHM_EC) {
        size_t xl, yl;
        const uint8_t *xp, *yp;
        if (!d->ta_major || d->ta_minor < 2 || len <= 0x1c) return KM_ERROR_UNSUPPORTED_ALGORITHM;
        if (!(xp = field(0xc, &xl)) || !(yp = field(0x14, &yl)))
            return KM_ERROR_KEY_EXPORT_OPTIONS_INVALID;
        int nid = curve_nid(xl);
        bssl::UniquePtr<EC_KEY> ec(EC_KEY_new_by_curve_name(nid));
        auto xb = bn(xp, xl), yb = bn(yp, yl);
        if (nid == NID_undef || !ec || !xb || !yb ||
            !EC_KEY_set_public_key_affine_coordinates(ec.get(), xb.get(), yb.get()) ||
            !EVP_PKEY_assign_EC_KEY(pkey.get(), ec.release()))
            return KM_ERROR_INVALID_KEY_BLOB;
    } else {
        return KM_ERROR_UNSUPPORTED_ALGORITHM;
    }
    return spki(pkey.get(), export_data);
}

keymaster_error_t delete_key(const keymaster1_device_t* km, const keymaster_key_blob_t* key) {
    if (!key || !key->key_material) return KM_ERROR_UNEXPECTED_NULL_POINTER;
    Device* d = dev_of(km);
    std::lock_guard<std::mutex> l(d->lock);
    Msg m(d);
    m.put32(0, CMD_DELETE_KEY);
    m.header(0xc);
    m.put32(4, m.len());
    m.put32(8, key->key_material_size);
    if (!m.append(key->key_material, key->key_material_size)) return KM_ERROR_INVALID_ARGUMENT;
    return m.send();
}

keymaster_error_t delete_all_keys(const keymaster1_device_t* km) {
    Device* d = dev_of(km);
    std::lock_guard<std::mutex> l(d->lock);
    Msg m(d);
    m.put32(0, CMD_DELETE_ALL_KEYS);
    m.header(4);
    return m.send();
}

keymaster_error_t send_abort(Device* d, keymaster_operation_handle_t op) {
    d->ec_ops.erase(op);
    Msg m(d);
    m.put32(0, CMD_ABORT);
    m.put64(4, op);
    m.header(0xc);
    return m.send();
}

keymaster_error_t begin(const keymaster1_device_t* km, keymaster_purpose_t purpose,
                        const keymaster_key_blob_t* key, const keymaster_key_param_set_t* in_params,
                        keymaster_key_param_set_t* out_params,
                        keymaster_operation_handle_t* op) {
    if (!key || !key->key_material) return KM_ERROR_UNEXPECTED_NULL_POINTER;
    if (!op) return KM_ERROR_OUTPUT_PARAMETER_NULL;
    if (out_params) {
        out_params->params = nullptr;
        out_params->length = 0;
    }
    Device* d = dev_of(km);
    std::lock_guard<std::mutex> l(d->lock);
    Msg m(d);
    m.put32(0, CMD_BEGIN);
    m.put32(4, purpose);
    m.header(0x18);
    m.put32(8, m.len());
    m.put32(0xc, key->key_material_size);
    if (!m.append(key->key_material, key->key_material_size)) return KM_ERROR_INVALID_ARGUMENT;
    uint32_t params_at = m.len(), n;
    if (!m.append_params(in_params, &n)) return KM_ERROR_INVALID_ARGUMENT;
    if (n) {
        m.put32(0x10, params_at);
        m.put32(0x14, n);
    }
    keymaster_error_t err = m.send();
    if (err) return err;

    *op = m.get64(0x10);
    uint32_t alg = m.get32(0x18);
    uint32_t count = m.get32(0xc), off = m.get32(8);
    if (count) {
        const uint8_t* e = m.rsp_data(off, count * kEntryLen);
        if (!out_params || !e) {
            send_abort(d, *op);
            return out_params ? KM_ERROR_INVALID_ARGUMENT : KM_ERROR_OUTPUT_PARAMETER_NULL;
        }
        err = parse_params(e, count, m.rsp_room() - off, out_params, false);
        if (err) {
            send_abort(d, *op);
            return err;
        }
    }
    if (alg == kAlgEc) d->ec_ops[*op] = purpose;
    return KM_ERROR_OK;
}

keymaster_error_t copy_output(Msg& m, uint32_t w, keymaster_blob_t* output) {
    uint32_t off = m.get32(w), len = m.get32(w + 4);
    if (!off || !len) return KM_ERROR_OK;
    if (!output) return KM_ERROR_OUTPUT_PARAMETER_NULL;
    const uint8_t* o = m.rsp_data(off, len);
    if (!o) return KM_ERROR_INVALID_ARGUMENT;
    auto* copy = static_cast<uint8_t*>(malloc(len));
    if (!copy) return KM_ERROR_MEMORY_ALLOCATION_FAILED;
    memcpy(copy, o, len);
    output->data = copy;
    output->data_length = len;
    return KM_ERROR_OK;
}

keymaster_error_t update(const keymaster1_device_t* km, keymaster_operation_handle_t op,
                         const keymaster_key_param_set_t* in_params, const keymaster_blob_t* input,
                         size_t* input_consumed, keymaster_key_param_set_t* out_params,
                         keymaster_blob_t* output) {
    if (!input_consumed) return KM_ERROR_OUTPUT_PARAMETER_NULL;
    *input_consumed = 0;
    if (out_params) {
        out_params->params = nullptr;
        out_params->length = 0;
    }
    if (output) {
        output->data = nullptr;
        output->data_length = 0;
    }
    Device* d = dev_of(km);
    std::lock_guard<std::mutex> l(d->lock);
    Msg m(d);
    m.put32(0, CMD_UPDATE);
    m.put64(4, op);
    m.header(0x1c);
    uint32_t n;
    if (!m.append_params(in_params, &n)) return KM_ERROR_INVALID_ARGUMENT;
    if (n) {
        m.put32(0xc, 0x1c);
        m.put32(0x10, n);
    }
    if (input && input->data && input->data_length) {
        uint32_t len = input->data_length < kMaxChunk ? input->data_length : kMaxChunk;
        m.put32(0x14, m.len());
        m.put32(0x18, len);
        if (!m.append(input->data, len)) return KM_ERROR_INVALID_ARGUMENT;
    }
    m.preseed(8, 0x14);
    m.preseed(0xc, 0x9fec - m.len());
    keymaster_error_t err = m.send();
    *input_consumed = m.get32(0x10);
    if (err) return err;
    return copy_output(m, 8, output);
}

/* ECDSA signature, DER -> {r off, r len, s off, s len} r s (app 1.4 and later) or r s */
keymaster_error_t ecdsa_to_ta(Device* d, const keymaster_blob_t* sig, std::vector<uint8_t>* out) {
    const uint8_t* p = sig->data;
    bssl::UniquePtr<ECDSA_SIG> s(d2i_ECDSA_SIG(nullptr, &p, sig->data_length));
    if (!s || p != sig->data + sig->data_length) return KM_ERROR_VERIFICATION_FAILED;
    const BIGNUM *r, *sv;
    ECDSA_SIG_get0(s.get(), &r, &sv);
    size_t rl = BN_num_bytes(r), sl = BN_num_bytes(sv);
    size_t hdr = d->ta_minor >= 4 ? 0x10 : 0;
    out->assign(hdr + rl + sl, 0);
    if (hdr) {
        uint32_t h[4] = {0x10, (uint32_t)rl, (uint32_t)(0x10 + rl), (uint32_t)sl};
        memcpy(out->data(), h, sizeof(h));
    }
    BN_bn2bin(r, out->data() + hdr);
    BN_bn2bin(sv, out->data() + hdr + rl);
    return KM_ERROR_OK;
}

/* ECDSA signature, the app's fixed-width r s -> DER */
keymaster_error_t ecdsa_from_ta(keymaster_blob_t* output) {
    if (!output->data || !output->data_length || output->data_length % 2)
        return KM_ERROR_UNKNOWN_ERROR;
    size_t half = output->data_length / 2;
    bssl::UniquePtr<ECDSA_SIG> s(ECDSA_SIG_new());
    BIGNUM* r = BN_bin2bn(output->data, half, nullptr);
    BIGNUM* sv = BN_bin2bn(output->data + half, half, nullptr);
    if (!s || !r || !sv || !ECDSA_SIG_set0(s.get(), r, sv)) {
        BN_free(r);
        BN_free(sv);
        return KM_ERROR_UNKNOWN_ERROR;
    }
    uint8_t* der = nullptr;
    int len = i2d_ECDSA_SIG(s.get(), &der);
    if (len <= 0) return KM_ERROR_UNKNOWN_ERROR;
    auto* copy = static_cast<uint8_t*>(malloc(len));
    if (!copy) {
        OPENSSL_free(der);
        return KM_ERROR_MEMORY_ALLOCATION_FAILED;
    }
    memcpy(copy, der, len);
    OPENSSL_free(der);
    free(const_cast<uint8_t*>(output->data));
    output->data = copy;
    output->data_length = len;
    return KM_ERROR_OK;
}

keymaster_error_t finish(const keymaster1_device_t* km, keymaster_operation_handle_t op,
                         const keymaster_key_param_set_t* in_params,
                         const keymaster_blob_t* signature, keymaster_key_param_set_t* out_params,
                         keymaster_blob_t* output) {
    if (out_params) {
        out_params->params = nullptr;
        out_params->length = 0;
    }
    if (output) {
        output->data = nullptr;
        output->data_length = 0;
    }
    Device* d = dev_of(km);
    std::lock_guard<std::mutex> l(d->lock);

    keymaster_purpose_t ec_purpose = static_cast<keymaster_purpose_t>(-1);
    auto it = d->ec_ops.find(op);
    if (it != d->ec_ops.end()) {
        ec_purpose = it->second;
        d->ec_ops.erase(it);
    }

    std::vector<uint8_t> sig;
    if (signature && signature->data && signature->data_length) {
        if (ec_purpose == KM_PURPOSE_VERIFY) {
            keymaster_error_t err = ecdsa_to_ta(d, signature, &sig);
            if (err) return err;
        } else {
            size_t len = signature->data_length < kMaxChunk ? signature->data_length : kMaxChunk;
            sig.assign(signature->data, signature->data + len);
        }
    }

    Msg m(d);
    m.put32(0, CMD_FINISH);
    m.put64(4, op);
    m.header(0x1c);
    /*
     * The stock module never got finish parameters to the app: it announced
     * them but wrote them elsewhere, so the app has only ever seen the count
     * and zeros. Keep it that way.
     */
    uint32_t n;
    if (!m.append_params(in_params, &n)) return KM_ERROR_INVALID_ARGUMENT;
    if (n) {
        memset(m.req() + 0x1c, 0, m.len() - 0x1c);
        m.put32(0xc, 0x1c);
        m.put32(0x10, n);
    }
    if (!sig.empty()) {
        m.put32(0x14, m.len());
        m.put32(0x18, sig.size());
        if (!m.append(sig.data(), sig.size())) return KM_ERROR_INVALID_ARGUMENT;
    }
    m.preseed(8, 0x10);
    m.preseed(0xc, 0x9ff0 - m.len());
    keymaster_error_t err = m.send();
    if (err) return err;
    err = copy_output(m, 8, output);
    if (err) return err;
    if (ec_purpose == KM_PURPOSE_SIGN && output && output->data) return ecdsa_from_ta(output);
    return KM_ERROR_OK;
}

keymaster_error_t abort_op(const keymaster1_device_t* km, keymaster_operation_handle_t op) {
    Device* d = dev_of(km);
    std::lock_guard<std::mutex> l(d->lock);
    return send_abort(d, op);
}

int close_device(hw_device_t* dev) {
    Device* d = reinterpret_cast<Device*>(dev);
    if (d->handle) QSEECom_shutdown_app(&d->handle);
    delete d;
    return 0;
}

int open_device(const hw_module_t* module, const char* name, hw_device_t** device) {
    if (strcmp(name, KEYSTORE_KEYMASTER)) return -EINVAL;

    /* the boot loader of the app sets this once kmota is in TrustZone */
    char v[PROPERTY_VALUE_MAX];
    for (int i = 0; property_get("vendor.keymaster.loaded", v, "") <= 0 || strcmp(v, "true"); i++) {
        if (i == 300) {
            ALOGE("vendor.keymaster.loaded never became true");
            return -ENODEV;
        }
        usleep(100000);
    }

    auto* d = new Device();
    if (QSEECom_start_app(&d->handle, "/vendor/firmware_mnt/image", "kmota", kSbLen)) {
        ALOGE("can't start kmota");
        delete d;
        return -ENODEV;
    }
    {
        Msg m(d);
        m.put32(0, CMD_GET_VERSION);
        m.header(4);
        if (m.send() != KM_ERROR_OK) {
            ALOGE("version query failed");
            QSEECom_shutdown_app(&d->handle);
            delete d;
            return -ENODEV;
        }
        d->ta_major = m.get32(0xc);
        d->ta_minor = m.get32(0x10);
        ALOGI("kmota API %u.%u, app %u.%u", m.get32(4), m.get32(8), d->ta_major, d->ta_minor);
    }

    keymaster1_device_t& km = d->km;
    km.common.tag = HARDWARE_DEVICE_TAG;
    km.common.version = 1;
    km.common.module = const_cast<hw_module_t*>(module);
    km.common.close = close_device;
    km.client_version = 1;
    km.flags = KEYMASTER_BLOBS_ARE_STANDALONE;
    km.context = d;
    km.get_supported_algorithms = get_supported_algorithms;
    km.get_supported_block_modes = get_supported_block_modes;
    km.get_supported_padding_modes = get_supported_padding_modes;
    km.get_supported_digests = get_supported_digests;
    km.get_supported_import_formats = get_supported_import_formats;
    km.get_supported_export_formats = get_supported_export_formats;
    km.add_rng_entropy = add_rng_entropy;
    km.generate_key = generate_key;
    km.get_key_characteristics = get_key_characteristics;
    km.import_key = import_key;
    km.export_key = export_key;
    km.delete_key = delete_key;
    km.delete_all_keys = delete_all_keys;
    km.begin = begin;
    km.update = update;
    km.finish = finish;
    km.abort = abort_op;
    *device = &km.common;
    return 0;
}

hw_module_methods_t methods = {.open = open_device};

}  // namespace

extern "C" __attribute__((visibility("default"))) struct keystore_module HAL_MODULE_INFO_SYM = {
        .common =
                {
                        .tag = HARDWARE_MODULE_TAG,
                        .module_api_version = KEYMASTER_MODULE_API_VERSION_1_0,
                        .hal_api_version = HARDWARE_HAL_API_VERSION,
                        .id = KEYSTORE_HARDWARE_MODULE_ID,
                        .name = "Keymaster in the kmota TrustZone app",
                        .author = "The LineageOS Project",
                        .methods = &methods,
                },
};
