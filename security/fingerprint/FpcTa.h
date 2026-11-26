/*
 * SPDX-FileCopyrightText: The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 *
 * The FPC1150 "fingerprints" TrustZone app on the OnePlus 2: its command
 * protocol, worked out from the stock client library's traffic and code.
 */

#pragma once

#include <stdint.h>

#include <mutex>
#include <string>
#include <vector>

struct QSEECom_handle;

class FpcTa {
  public:
    /* app status codes the callers act on */
    static constexpr int kFingerPresent = 5;
    static constexpr int kFingerLost = 6;
    static constexpr int kTooFast = 6;
    static constexpr int kSensorError = 10;
    static constexpr int kStaleChallenge = 8;

    struct EnrolStep {
        uint32_t progress;  /* percent */
        uint32_t quality;
        uint32_t result;    /* 0 good, 3 dirty, 4/5 partial, else failure */
    };

    struct IdentifyResult {
        uint32_t result;  /* 1 match, 2 match and template updated */
        uint32_t index;
    };

    ~FpcTa();

    /* starts the app, hands it the auth token key from kmota, initializes it */
    bool open();

    int wakeup_setup();
    int wakeup_qualification();
    int check_finger_lost();
    int capture_image();
    int image_quality(uint32_t* q);
    int deep_sleep();

    int begin_enrol();
    int enrol(EnrolStep* out);
    int end_enrol();  /* >= 0: new template index */
    int remaining_touches(uint32_t* n);

    int begin_identify(const std::vector<uint32_t>& indices);
    int identify(IdentifyResult* out);
    int end_identify();

    int template_count(uint32_t* n);
    int indices(std::vector<uint32_t>* out);
    int template_id(uint32_t index, uint32_t* fid);
    int delete_template(uint32_t index);
    int set_active_set(uint32_t gid);
    int db_id(uint64_t* id);

    int auth_challenge(uint64_t* challenge);
    int set_auth_challenge(uint64_t challenge);
    int validate_auth_token(const uint8_t* hat, size_t len);
    int auth_token(uint8_t* hat, size_t len);

    int load_db(const std::string& path);
    int store_db(const std::string& path);

  private:
    struct IonBuf;

    void begin_cmd(uint32_t id);
    int send(uint32_t req_len, uint32_t rsp_off, uint32_t rsp_len, uint32_t status_off);
    int cmd(uint32_t id, uint32_t arg);
    int get32(uint32_t id, uint32_t* v);
    int get64(uint32_t id, uint64_t* v);
    int set64(uint32_t id, uint64_t v);
    int data_msg(uint32_t id, const void* buf, uint32_t len);
    int ion_cmd(uint32_t id, IonBuf* buf);
    bool send_auth_key();

    uint32_t rd32(uint32_t off) const;
    void wr32(uint32_t off, uint32_t v);

    QSEECom_handle* handle_ = nullptr;
    uint8_t* sb_ = nullptr;
    uint32_t storage_type_ = 0;
    std::mutex lock_;
};
