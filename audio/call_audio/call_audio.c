/*
 * SPDX-FileCopyrightText: The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 *
 * Circuit-switched call audio: the modem's voice stream runs on the ADSP
 * (q6voice "CS-Voice") while its front end is open. Applies the [on]
 * section of the config, holds the CS-Voice playback and capture streams
 * until SIGTERM, then applies [off].
 *
 * Config lines: "control name=value" under [on] / [off].
 */
#define LOG_TAG "call_audio"

#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <log/log.h>
#include <tinyalsa/asoundlib.h>

#define CARD 0
#define CONFIG "/vendor/etc/call_audio.conf"

static volatile sig_atomic_t stop;

static void on_signal(int sig) {
    (void)sig;
    stop = 1;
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
    if (mixer_ctl_get_type(ctl) == MIXER_CTL_TYPE_ENUM) return mixer_ctl_set_enum_by_string(ctl, value);

    v = strtol(value, &end, 0);
    if (*end) {
        ALOGE("bad value '%s' for '%s'", value, name);
        return -EINVAL;
    }
    n = mixer_ctl_get_num_values(ctl);
    for (i = 0; i < n; i++)
        if (mixer_ctl_set_value(ctl, i, v)) return -EIO;
    return 0;
}

static void apply(struct mixer* mixer, const char* section) {
    char line[256], cur[32] = "";
    FILE* f = fopen(CONFIG, "r");

    if (!f) {
        ALOGE("cannot open %s: %s", CONFIG, strerror(errno));
        return;
    }
    while (fgets(line, sizeof(line), f)) {
        char* eq;

        line[strcspn(line, "\r\n")] = 0;
        if (!line[0] || line[0] == '#') continue;
        if (line[0] == '[') {
            snprintf(cur, sizeof(cur), "%.*s", (int)strcspn(line + 1, "]"), line + 1);
            continue;
        }
        if (strcmp(cur, section)) continue;
        eq = strrchr(line, '=');
        if (!eq) continue;
        *eq = 0;
        if (set_ctl(mixer, line, eq + 1)) ALOGE("[%s] %s=%s failed", section, line, eq + 1);
    }
    fclose(f);
}

static struct pcm* open_stream(unsigned int device, unsigned int flags) {
    struct pcm_config config = {
            .channels = 1,
            .rate = 8000,
            .period_size = 1024,
            .period_count = 2,
            .format = PCM_FORMAT_S16_LE,
    };
    struct pcm* pcm = pcm_open(CARD, device, flags, &config);

    if (!pcm || !pcm_is_ready(pcm)) {
        ALOGE("%s stream: %s", flags & PCM_IN ? "capture" : "playback",
              pcm ? pcm_get_error(pcm) : "no memory");
        if (pcm) pcm_close(pcm);
        return NULL;
    }
    if (pcm_prepare(pcm)) ALOGE("prepare: %s", pcm_get_error(pcm));
    return pcm;
}

int main(int argc, char** argv) {
    unsigned int device = argc > 1 ? atoi(argv[1]) : 2;
    struct pcm *rx = NULL, *tx = NULL;
    struct mixer* mixer;

    signal(SIGTERM, on_signal);
    signal(SIGINT, on_signal);

    mixer = mixer_open(CARD);
    if (!mixer) {
        ALOGE("no mixer on card %d", CARD);
        return 1;
    }

    apply(mixer, "on");
    rx = open_stream(device, PCM_OUT);
    tx = open_stream(device, PCM_IN);
    ALOGI("call audio on (rx %s, tx %s)", rx ? "up" : "failed", tx ? "up" : "failed");

    while (!stop) pause();

    if (tx) pcm_close(tx);
    if (rx) pcm_close(rx);
    apply(mixer, "off");
    mixer_close(mixer);
    ALOGI("call audio off");
    return 0;
}
