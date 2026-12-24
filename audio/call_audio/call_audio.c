/*
 * SPDX-FileCopyrightText: The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 *
 * Circuit-switched call audio: the modem's voice stream runs on the ADSP
 * (q6voice "CS-Voice") while its front end is open. Applies the [on]
 * section of the config, holds the CS-Voice playback and capture streams
 * until SIGTERM, then applies [off].
 *
 * The audio HAL says where the call plays (vendor.audio.call_device):
 * "handset" uses [on]/[off], another device, as "speaker", its own sections
 * [speaker-on]/[speaker-off], or the handset's if it has none. When it
 * changes, the streams close, the old device's off section and the new
 * one's on section apply, and the streams open again: a back end added
 * under a running stream stays silent.
 *
 * If the sound card goes away under a call (the ADSP restarted), close
 * everything so the card can go, and exit: init starts this again while the
 * call lasts, and it waits for the new card.
 *
 * Config lines: "control name=value" under [on] / [off]. A list of values
 * separated by spaces sets the elements of a control in turn; "@path" writes
 * a file into a byte control (one that is missing is skipped).
 */
#define LOG_TAG "call_audio"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/ioctl.h>
#include <sys/system_properties.h>
#include <unistd.h>

#include <log/log.h>
#include <sound/asound.h>
#include <tinyalsa/asoundlib.h>

#define CARD 0
#define CONFIG "/vendor/etc/call_audio.conf"
#define CARD_WAIT_MS 30000
#define CARD_RETRY_MS 500
#define VOICE_WAIT_MS 10000
#define DEVICE_PROPERTY "vendor.audio.call_device"
#define DEVICE_POLL_MS 200
#define VSID_PROPERTY "vendor.qmiril.call_vsid"
/* the secondary subscription's voice system id (the radio HAL's NAS 0x7C) */
#define SECONDARY_VSID "10DC1000"

enum wait_result { WAIT_STOP, WAIT_CARD_GONE, WAIT_DEVICE };

static volatile sig_atomic_t stop;

static void on_signal(int sig) {
    (void)sig;
    stop = 1;
}

static int set_ctl_file(struct mixer_ctl* ctl, const char* path) {
    FILE* f = fopen(path, "rb");
    void* data = NULL;
    long size;
    int ret = -EIO;

    if (!f) {
        ALOGW("no %s: %s", path, strerror(errno));
        return 0;
    }
    if (fseek(f, 0, SEEK_END) || (size = ftell(f)) <= 0 || fseek(f, 0, SEEK_SET)) goto out;
    data = malloc(size);
    if (!data || fread(data, 1, size, f) != (size_t)size) goto out;
    ret = mixer_ctl_set_array(ctl, data, size);
out:
    free(data);
    fclose(f);
    return ret;
}

static int set_ctl(struct mixer* mixer, const char* name, const char* value) {
    struct mixer_ctl* ctl = mixer_get_ctl_by_name(mixer, name);
    unsigned int i, n;
    char* end;
    long v;

    if (!ctl) {
        ALOGE("no control '%s'", name);
        return -ENOENT;
    }
    if (value[0] == '@') return set_ctl_file(ctl, value + 1);
    if (mixer_ctl_get_type(ctl) == MIXER_CTL_TYPE_ENUM) return mixer_ctl_set_enum_by_string(ctl, value);

    /* one value for every element, or one value per element */
    n = mixer_ctl_get_num_values(ctl);
    for (i = 0; i < n; i++) {
        if (i == 0 || *value) {
            v = strtol(value, &end, 0);
            if (end == value || (*end && *end != ' ')) {
                ALOGE("bad value '%s' for '%s'", value, name);
                return -EINVAL;
            }
            value = end + strspn(end, " ");
        }
        if (mixer_ctl_set_value(ctl, i, v)) return -EIO;
    }
    return 0;
}

/* Apply a section, or only look if it is there (no mixer) */
static bool apply(struct mixer* mixer, const char* section) {
    char line[256], cur[32] = "";
    FILE* f = fopen(CONFIG, "r");
    bool found = false;

    if (!f) {
        ALOGE("cannot open %s: %s", CONFIG, strerror(errno));
        return false;
    }
    while (fgets(line, sizeof(line), f)) {
        char* eq;

        line[strcspn(line, "\r\n")] = 0;
        if (!line[0] || line[0] == '#') continue;
        if (line[0] == '[') {
            snprintf(cur, sizeof(cur), "%.*s", (int)strcspn(line + 1, "]"), line + 1);
            found |= !strcmp(cur, section);
            continue;
        }
        if (!mixer || strcmp(cur, section)) continue;
        eq = strrchr(line, '=');
        if (!eq) continue;
        *eq = 0;
        if (set_ctl(mixer, line, eq + 1)) ALOGE("[%s] %s=%s failed", section, line, eq + 1);
    }
    fclose(f);
    return found;
}

static void apply_device(struct mixer* mixer, const char* device, const char* state) {
    char section[32];

    snprintf(section, sizeof(section), "%s-%s", device, state);
    apply(mixer, apply(NULL, section) ? section : state);
}

static struct pcm* open_stream(unsigned int device, unsigned int flags) {
    struct pcm_config config = {
            .channels = 1,
            .rate = 8000,
            .period_size = 1024,
            .period_count = 2,
            .format = PCM_FORMAT_S16_LE,
    };
    struct pcm* pcm;

    /*
     * Right after the ADSP restarted, its voice services take a moment
     * longer than the sound card: retry for a while.
     */
    for (int waited = 0;; waited += CARD_RETRY_MS) {
        pcm = pcm_open(CARD, device, flags, &config);
        if (!pcm || !pcm_is_ready(pcm)) {
            ALOGE("%s stream: %s", flags & PCM_IN ? "capture" : "playback",
                  pcm ? pcm_get_error(pcm) : "no memory");
            if (pcm) pcm_close(pcm);
            return NULL;
        }
        if (!pcm_prepare(pcm)) return pcm;
        if (stop || waited >= VOICE_WAIT_MS) break;
        pcm_close(pcm);
        usleep(CARD_RETRY_MS * 1000);
    }
    ALOGE("prepare: %s", pcm_get_error(pcm));
    return pcm;
}

/*
 * The ADSP has one voice session per modem subscription: attach the call to
 * the one of the SIM it is on, which the radio HAL names before it starts us.
 */
static void select_subscription(struct mixer* mixer) {
    char vsid[PROP_VALUE_MAX] = "";
    const char* sub;

    __system_property_get(VSID_PROPERTY, vsid);
    sub = strcasecmp(vsid, SECONDARY_VSID) ? "Primary" : "Secondary";
    if (set_ctl(mixer, "Voice Subscription", sub))
        ALOGE("Voice Subscription=%s failed", sub);
    else
        ALOGI("call on the %s subscription (voice system id %s)", sub, vsid[0] ? vsid : "unset");
}

static void get_device(char device[PROP_VALUE_MAX]) {
    if (__system_property_get(DEVICE_PROPERTY, device) <= 0) strcpy(device, "handset");
}

/* Wait for SIGTERM, the card going away, or the call moving to another device. */
static enum wait_result wait_for_change(const char* device) {
    char now[PROP_VALUE_MAX];
    char path[32];
    int subscribe = 1;
    enum wait_result result = WAIT_STOP;
    int fd;

    snprintf(path, sizeof(path), "/dev/snd/controlC%d", CARD);
    fd = open(path, O_RDONLY | O_CLOEXEC);
    /* only a subscribed control file is woken up when the card disconnects */
    if (fd >= 0 && ioctl(fd, SNDRV_CTL_IOCTL_SUBSCRIBE_EVENTS, &subscribe) < 0) {
        ALOGE("cannot watch %s: %s", path, strerror(errno));
        close(fd);
        fd = -1;
    }
    while (!stop) {
        struct pollfd pfd = {.fd = fd, .events = POLLIN};
        struct snd_ctl_event event;

        get_device(now);
        if (strcmp(now, device)) {
            result = WAIT_DEVICE;
            break;
        }
        if (fd < 0) {
            usleep(DEVICE_POLL_MS * 1000);
            continue;
        }
        if (poll(&pfd, 1, DEVICE_POLL_MS) <= 0) continue; /* timeout, or EINTR: SIGTERM */
        if (pfd.revents & (POLLERR | POLLHUP | POLLNVAL)) {
            result = WAIT_CARD_GONE;
            break;
        }
        if ((pfd.revents & POLLIN) && read(fd, &event, sizeof(event)) < 0 && errno == ENODEV) {
            result = WAIT_CARD_GONE;
            break;
        }
    }
    if (fd >= 0) close(fd);
    return result;
}

int main(int argc, char** argv) {
    unsigned int stream = argc > 1 ? atoi(argv[1]) : 2;
    struct pcm *rx = NULL, *tx = NULL;
    char device[PROP_VALUE_MAX];
    struct mixer* mixer;

    signal(SIGTERM, on_signal);
    signal(SIGINT, on_signal);

    /* the card may still be on its way, while the ADSP boots */
    for (int waited = 0; !(mixer = mixer_open(CARD)); waited += CARD_RETRY_MS) {
        if (stop || waited >= CARD_WAIT_MS) {
            ALOGE("no mixer on card %d", CARD);
            return 1;
        }
        usleep(CARD_RETRY_MS * 1000);
    }

    for (;;) {
        enum wait_result result;

        get_device(device);
        select_subscription(mixer);
        apply_device(mixer, device, "on");
        rx = open_stream(stream, PCM_OUT);
        tx = open_stream(stream, PCM_IN);
        ALOGI("call audio on: %s (rx %s, tx %s)", device, rx ? "up" : "failed",
              tx ? "up" : "failed");

        result = wait_for_change(device);
        if (tx) pcm_close(tx);
        if (rx) pcm_close(rx);
        tx = rx = NULL;

        if (result == WAIT_CARD_GONE) {
            ALOGE("sound card %d disconnected, restarting", CARD);
            mixer_close(mixer);
            return 1;
        }
        apply_device(mixer, device, "off");
        if (result == WAIT_STOP) break;
    }

    mixer_close(mixer);
    ALOGI("call audio off");
    return 0;
}
