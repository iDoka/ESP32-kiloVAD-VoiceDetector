/*
 * SPDX-FileCopyrightText: 2026 Dmitry Murzinov
 *
 * SPDX-License-Identifier: MIT
 */
/*
 * compare_main.c -- kiloVAD and the VADNet of esp-sr over the same recordings on one board.
 *
 * The recordings are read from the flash partition "audio" (image of tools/make_audio_image.py: "KVAU", number of
 * clips, samples per clip, then the 16-bit samples of all clips).  Every clip starts from a new instance of the
 * detector (clean() of VADNet does not give the states of a new instance, see the line "CMP cleancheck").  A
 * chunk is copied to RAM before the detector is called, and only the call is timed (esp_timer, microseconds;
 * interrupts as in an ordinary application, task at the priority of the main task).
 *
 * VADNet gives no score, only a state per 32 ms frame, so it is run once per setting: every operating mode with
 * the trigger lengths of the AFE (128 ms of speech, 1000 ms of pause), and a sweep of the detection threshold
 * with the shortest trigger lengths and with those of the AFE.  kiloVAD prints its score per decision, from which
 * every threshold can be evaluated on the host, and is run through its esp-sr shaped interface as well.
 *
 * Lines of the report (parsed by tools/compare_eval.py):
 *   CMP begin
 *   CMP sys idf <version> chip <model> rev <r> cpu_hz <f> esp_sr <version> ...
 *   CMP audio clips <n> samples <total>
 *   CMP mem <what> internal <bytes> spiram <bytes>           (heap taken by the step)
 *   CMP mode <engine> <mode> thr <t> energy_thr <e> chunk <samples>
 *   CMP setthr <engine> ask <t> ret <r> got <t>
 *   CMP setenergy <engine> ask <e> ret <r> got <e>
 *   CMP cleancheck <engine> frames <n> differ <n>            (clean() against a new instance, first clips)
 *   CMP cleanclip <engine> <clip> frames <n> differ <n> first <frame>
 *   CMP pass <id> <engine> mode <m> thr <t> min_speech <ms> min_noise <ms> energy_thr <e> chunk <samples>
 *   CMP v <id> <clip> <frames> <states, 4 per hex digit, first frame in the top bit>
 *   CMP time <id> calls <n> us <total> min_us <t> max_us <t>
 *   CMP kilo <id> hop <frames> frontend <name> kernels <name>
 *   CMP k <id> <clip> <first decision> <hex scores, 8 digits each>
 *   CMP done
 */
#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sdkconfig.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_chip_info.h"
#include "esp_heap_caps.h"
#include "esp_idf_version.h"
#include "esp_partition.h"
#include "esp_private/esp_clk.h"
#include "esp_timer.h"

#include "esp_vadn_iface.h"
#include "esp_vadn_models.h"
#include "model_path.h"

#include "kilovad.h"
#include "kilovad_vadn.h"

#define MAX_CLIPS 512
#define MAX_CHUNK 3200

static const int16_t *s_clip[MAX_CLIPS];
static uint32_t s_len[MAX_CLIPS];
static int s_clips;
static int16_t s_buf[MAX_CHUNK];
static int s_pass;

static size_t free_int(void)
{
    return heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
}

static size_t free_ext(void)
{
    return heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
}

static int load_audio(void)
{
    const esp_partition_t *part = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, 0x40, "audio");
    const void *map;
    esp_partition_mmap_handle_t handle;

    if (part == NULL || esp_partition_mmap(part, 0, part->size, ESP_PARTITION_MMAP_DATA, &map, &handle) != ESP_OK) {
        printf("CMP error no audio partition\n");
        return -1;
    }
    const uint32_t *head = map;
    if (memcmp(head, "KVAU", 4) != 0 || head[1] == 0 || head[1] > MAX_CLIPS) {
        printf("CMP error no audio image in the partition\n");
        return -1;
    }
    s_clips = (int)head[1];
    const int16_t *pcm = (const int16_t *)(head + 2 + s_clips);
    uint64_t total = 0;
    for (int i = 0; i < s_clips; i++) {
        s_clip[i] = pcm;
        s_len[i] = head[2 + i];
        pcm += s_len[i];
        total += s_len[i];
    }
    if ((const uint8_t *)pcm > (const uint8_t *)map + part->size) {
        printf("CMP error audio image larger than the partition\n");
        return -1;
    }
    printf("CMP audio clips %d samples %" PRIu64 "\n", s_clips, total);
    return 0;
}

/* One setting of a detector with the esp-sr interface over all clips.  thr < 0 and a NaN energy threshold keep
   what the mode sets.  With quiet != 0 nothing is printed and the states go to `keep` (one byte per frame). */
static int s_frames_of;                                 /* chunk size of the latest pass, samples */

static long iface_pass(const char *engine, const esp_vadn_iface_t *iface, const char *model, int mode, float thr,
                       int min_speech, int min_noise, float energy_thr, int fresh, uint8_t *keep, long keep_len)
{
    model_iface_data_t *m = iface->create(model, (vad_mode_t)mode, 1, min_speech, min_noise);
    if (m == NULL) {
        printf("CMP error create %s mode %d min_speech %d min_noise %d\n", engine, mode, min_speech, min_noise);
        return -1;
    }
    if (thr >= 0) {
        iface->set_det_threshold(m, thr);
    }
    if (!isnan(energy_thr)) {
        iface->set_energy_threshold(m, energy_thr);
    }
    const int chunk = iface->get_samp_chunksize(m);
    const int id = keep == NULL ? s_pass++ : -1;
    s_frames_of = chunk;
    if (keep == NULL) {
        printf("CMP pass %d %s mode %d thr %.4f min_speech %d min_noise %d energy_thr %.1f chunk %d\n", id, engine,
               mode, (double)iface->get_det_threshold(m), min_speech, min_noise,
               (double)iface->get_energy_threshold(m), chunk);
    }
    int64_t us = 0, lo = INT64_MAX, hi = 0;
    long calls = 0;
    for (int c = 0; c < s_clips; c++) {
        const int frames = (int)(s_len[c] / (uint32_t)chunk);
        if (fresh) {
            iface->destroy(m);
            m = iface->create(model, (vad_mode_t)mode, 1, min_speech, min_noise);
            if (thr >= 0) {
                iface->set_det_threshold(m, thr);
            }
            if (!isnan(energy_thr)) {
                iface->set_energy_threshold(m, energy_thr);
            }
        } else {
            iface->clean(m);
        }
        if (keep == NULL) {
            printf("CMP v %d %d %d ", id, c, frames);
        }
        unsigned nibble = 0;
        for (int f = 0; f < frames; f++) {
            memcpy(s_buf, s_clip[c] + (size_t)f * chunk, (size_t)chunk * sizeof(int16_t));
            const int64_t t0 = esp_timer_get_time();
            const vad_state_t st = iface->detect(m, s_buf);
            const int64_t dt = esp_timer_get_time() - t0;
            us += dt;
            lo = dt < lo ? dt : lo;
            hi = dt > hi ? dt : hi;
            const unsigned bit = st == VAD_SPEECH;
            if (keep != NULL) {
                if (calls < keep_len) {
                    keep[calls] = (uint8_t)bit;
                }
            } else {
                nibble = (nibble << 1) | bit;
                if ((f & 3) == 3 || f == frames - 1) {
                    putchar("0123456789abcdef"[(nibble << (3 - (f & 3))) & 15]);
                    nibble = 0;
                }
            }
            calls++;
        }
        if (keep == NULL) {
            putchar('\n');
        }
    }
    if (keep == NULL) {
        printf("CMP time %d calls %ld us %" PRId64 " min_us %" PRId64 " max_us %" PRId64 "\n", id, calls, us, lo, hi);
    }
    iface->destroy(m);
    return calls;
}

static void clean_check(const char *engine, const esp_vadn_iface_t *iface, const char *model)
{
    enum { N = 4096 };
    uint8_t *a = malloc(N), *b = malloc(N);
    const int saved = s_clips;

    s_clips = s_clips > 4 ? 4 : s_clips;                 /* a few clips are enough */
    memset(a, 0, N);
    memset(b, 0, N);
    const long n = iface_pass(engine, iface, model, 1, -1, 128, 1000, NAN, 0, a, N);
    iface_pass(engine, iface, model, 1, -1, 128, 1000, NAN, 1, b, N);
    int bad = 0;
    long at = 0;
    for (long i = 0; i < n && i < N; i++) {
        bad += a[i] != b[i];
    }
    printf("CMP cleancheck %s frames %ld differ %d\n", engine, n < N ? n : (long)N, bad);
    for (int c = 0; c < s_clips && s_frames_of != 0; c++) {          /* where: per clip, count and first frame */
        const long frames = (long)(s_len[c] / (uint32_t)s_frames_of);
        int d = 0;
        long first = -1;
        for (long i = 0; i < frames && at + i < N; i++) {
            if (a[at + i] != b[at + i]) {
                d++;
                first = first < 0 ? i : first;
            }
        }
        printf("CMP cleanclip %s %d frames %ld differ %d first %ld\n", engine, c, frames, d, first);
        at += frames;
    }
    s_clips = saved;
    free(a);
    free(b);
}

static void probe(const char *engine, const esp_vadn_iface_t *iface, const char *model)
{
    static const float ask[] = { -0.5f, 0.0f, 0.001f, 0.01f, 0.05f, 0.5f, 0.95f, 0.99f, 0.999f, 1.0f, 1.5f };
    static const float ask_e[] = { -200.0f, -100.0f, -60.0f, -20.0f, 0.0f, 10.0f };

    for (int mode = 0; mode <= 4; mode++) {
        const size_t i0 = free_int(), e0 = free_ext();
        model_iface_data_t *m = iface->create(model, (vad_mode_t)mode, 1, 128, 1000);
        if (m == NULL) {
            printf("CMP error create %s mode %d\n", engine, mode);
            continue;
        }
        if (mode == 0) {
            printf("CMP mem %s_create internal %d spiram %d\n", engine, (int)(i0 - free_int()), (int)(e0 - free_ext()));
        }
        printf("CMP mode %s %d thr %.4f energy_thr %.1f chunk %d\n", engine, mode, (double)iface->get_det_threshold(m),
               (double)iface->get_energy_threshold(m), iface->get_samp_chunksize(m));
        if (mode == 1) {
            for (size_t i = 0; i < sizeof(ask) / sizeof(ask[0]); i++) {
                const int ret = iface->set_det_threshold(m, ask[i]);
                printf("CMP setthr %s ask %.4f ret %d got %.4f\n", engine, (double)ask[i], ret,
                       (double)iface->get_det_threshold(m));
            }
            for (size_t i = 0; i < sizeof(ask_e) / sizeof(ask_e[0]); i++) {
                const int ret = iface->set_energy_threshold(m, ask_e[i]);
                printf("CMP setenergy %s ask %.1f ret %d got %.1f\n", engine, (double)ask_e[i], ret,
                       (double)iface->get_energy_threshold(m));
            }
        }
        iface->destroy(m);
    }
}

static void sweeps(const char *engine, const esp_vadn_iface_t *iface, const char *model, int raw_speech, int raw_noise)
{
    static const float thr[] = { 0.1f, 0.15f, 0.2f, 0.3f, 0.4f, 0.5f, 0.6f, 0.7f, 0.8f, 0.9f, 0.95f, 0.98f, 0.995f, 0.9999f };

    for (int mode = 0; mode <= 4; mode++) {              /* every mode as shipped, trigger lengths of the AFE */
        iface_pass(engine, iface, model, mode, -1, 128, 1000, NAN, 1, NULL, 0);
    }
    for (size_t i = 0; i < sizeof(thr) / sizeof(thr[0]); i++) {     /* raw decisions, energy gate off */
        iface_pass(engine, iface, model, 1, thr[i], raw_speech, raw_noise, -100.0f, 1, NULL, 0);
    }
    for (size_t i = 0; i < sizeof(thr) / sizeof(thr[0]); i++) {     /* trigger lengths of the AFE */
        iface_pass(engine, iface, model, 1, thr[i], 128, 1000, NAN, 1, NULL, 0);
    }
    /* The energy gate and the trigger lengths apart, at the thresholds of modes 4 and 0: decisions per frame with
       the gate as created, then the trigger lengths with the gate off. */
    static const float thr2[] = { 0.1f, 0.5f };
    for (size_t i = 0; i < sizeof(thr2) / sizeof(thr2[0]); i++) {
        iface_pass(engine, iface, model, 1, thr2[i], raw_speech, raw_noise, NAN, 1, NULL, 0);
    }
    for (size_t i = 0; i < sizeof(thr2) / sizeof(thr2[0]); i++) {
        iface_pass(engine, iface, model, 1, thr2[i], 128, 1000, -100.0f, 1, NULL, 0);
    }
}

static void kilo_pass(int hop)
{
    const size_t i0 = free_int(), e0 = free_ext();
    kilovad_t *vad = kilovad_create(hop);
    if (vad == NULL) {
        printf("CMP error kilovad_create\n");
        return;
    }
    const int id = s_pass++;
    const int chunk = kilovad_chunk_samples(vad);
    printf("CMP mem kilovad_create internal %d spiram %d\n", (int)(i0 - free_int()), (int)(e0 - free_ext()));
    printf("CMP kilo %d hop %d frontend %s kernels %s\n", id, hop, kilovad_frontend_name(), kilovad_kernels_name());
    int64_t us = 0, lo = INT64_MAX, hi = 0;
    long calls = 0;
    for (int c = 0; c < s_clips; c++) {
        const int chunks = (int)(s_len[c] / (uint32_t)chunk);
        int n = 0;
        kilovad_reset(vad);
        for (int f = 0; f < chunks; f++) {
            int32_t score;
            memcpy(s_buf, s_clip[c] + (size_t)f * chunk, (size_t)chunk * sizeof(int16_t));
            const int64_t t0 = esp_timer_get_time();
            const int got = kilovad_process(vad, s_buf, &score);
            const int64_t dt = esp_timer_get_time() - t0;
            if (!got) {
                continue;
            }
            us += dt;
            lo = dt < lo ? dt : lo;
            hi = dt > hi ? dt : hi;
            calls++;
            if (n % 32 == 0) {
                printf("%sCMP k %d %d %d ", n ? "\n" : "", id, c, n);
            }
            printf("%08" PRIx32, (uint32_t)score);
            n++;
        }
        if (n) {
            putchar('\n');
        }
    }
    printf("CMP time %d calls %ld us %" PRId64 " min_us %" PRId64 " max_us %" PRId64 "\n", id, calls, us, lo, hi);
    kilovad_destroy(vad);
}

void app_main(void)
{
    esp_chip_info_t chip;

    vTaskDelay(pdMS_TO_TICKS(1500));
    printf("\nCMP begin\n");
    esp_chip_info(&chip);
    printf("CMP sys idf %s chip %s rev %d.%d cpu_hz %d tick_hz %d priority %d internal_free %d spiram_free %d\n",
           esp_get_idf_version(), CONFIG_IDF_TARGET, chip.revision / 100, chip.revision % 100, esp_clk_cpu_freq(),
           configTICK_RATE_HZ, (int)uxTaskPriorityGet(NULL), (int)free_int(), (int)free_ext());
    if (load_audio() != 0) {
        printf("CMP done\n");
        return;
    }

    size_t i0 = free_int(), e0 = free_ext();
    srmodel_list_t *models = esp_srmodel_init("model");
    char *name = models ? esp_srmodel_filter(models, ESP_VADN_PREFIX, NULL) : NULL;
    const esp_vadn_iface_t *vadnet = name ? esp_vadn_handle_from_name(name) : NULL;
    printf("CMP mem srmodel_init internal %d spiram %d\n", (int)(i0 - free_int()), (int)(e0 - free_ext()));
    if (vadnet != NULL) {
        printf("CMP model %s\n", name);
        probe("vadnet", vadnet, name);
        clean_check("vadnet", vadnet, name);
        sweeps("vadnet", vadnet, name, 32, 32);
    } else {
        printf("CMP error no VADNet model in the model partition\n");
    }

    printf("CMP selftest %d\n", kilovad_selftest());
    probe("kilovad", &kilovad_vadn_iface, "kilovad_hop3");
    clean_check("kilovad", &kilovad_vadn_iface, "kilovad_hop3");
    for (int mode = 0; mode <= 4; mode++) {
        iface_pass("kilovad", &kilovad_vadn_iface, "kilovad_hop3", mode, -1, 128, 1000, NAN, 1, NULL, 0);
    }
    kilo_pass(1);
    kilo_pass(3);
    kilo_pass(5);
    printf("CMP done\n");
}
