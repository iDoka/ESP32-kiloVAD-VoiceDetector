/*
 * SPDX-FileCopyrightText: 2026 Dmitry Murzinov
 *
 * SPDX-License-Identifier: MIT
 */
/*
 * pipeline_main.c -- the detector on an embedded recording, once with the C kernels and once with the vector
 * kernels, for chunks of 10, 30 and 50 ms; every score is printed for an exact comparison on the host.
 *
 * Times come from esp_timer (a hardware timer, microseconds).  On a board they are real time, measured as an
 * application would see it: the task runs at the priority of the main task with the tick interrupt and all other
 * interrupts of a default configuration enabled, so a decision that an interrupt falls into takes longer (the
 * report gives the mean, the shortest and the longest decision).  In QEMU started with "-icount shift=0" one
 * microsecond of that clock is 1000 executed instructions.
 *
 * Lines of the report (parsed by tools/check_target.py):
 *   KV begin
 *   KV sys idf <version> chip <model> rev <major.minor> cores <n> cpu_hz <f> tick_hz <f> priority <p> core <c>
 *   KV cfg <compiler optimisation, flash mode and speed, cache geometry: from the configuration of the build>
 *   KV clock cycles <n> us <t>                    (a stretch of the cycle counter of the CPU and its length by
 *                                                  esp_timer: the clock the core really runs at, against cpu_hz
 *                                                  of KV sys; cycles 0: the counter did not move)
 *   KV selftest <result> kernels <name>
 *   KV frontend <name>
 *   KV f <stretch> <a|c> <hex words>              (float front end: the FFT kernel in use (a) and the plain C FFT
 *                                                  of ref_fft.c (c) on two stretches of the recording, 512 words)
 *   KV fft kernel_us <t> c_us <t> words <n> differ <n>
 *   KV fftbench calls <n> kernel_us <t> c_us <t>  (the two FFTs again, <n> calls each with warm caches)
 *   KV run hop <frames> accel <0|1> kernels <name> decisions <n> us <total> min_us <t> max_us <t> heap <bytes>
 *   KV s <hop> <accel> <hex score> ...            (up to 16 scores per line)
 *   KV v <hop> <mode> <states as 0/1 characters>
 *   KV prof hop <frames> decisions <n> chunks <n> push_us <t> features_us <t> net_c_us <t> net_acc_us <t>
 *                                                 (stages summed over the recording: push over all chunks, the
 *                                                  rest over the decisions; net_acc is the network with the
 *                                                  accelerated kernels, equal to net_c where there are none)
 *   KV done
 */
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sdkconfig.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_chip_info.h"
#include "esp_cpu.h"
#include "esp_heap_caps.h"
#include "esp_idf_version.h"
#include "esp_private/esp_clk.h"
#include "esp_timer.h"

#include "kilovad.h"
#include "kilovad_vadn.h"
#include "kilovad_priv.h"

extern const uint8_t pcm_start[] asm("_binary_test_pcm_start");
extern const uint8_t pcm_end[] asm("_binary_test_pcm_end");

static int16_t s_chunk[KILOVAD_MAX_HOP_FRAMES * KILOVAD_FRAME_SAMPLES];

static void run_scores(int hop, int accel, int32_t *scores, long n_samples)
{
    kilovad_use_accel(accel);
    const size_t before = heap_caps_get_free_size(MALLOC_CAP_DEFAULT);
    kilovad_t *vad = kilovad_create(hop);
    const size_t heap = before - heap_caps_get_free_size(MALLOC_CAP_DEFAULT);
    const int chunk = kilovad_chunk_samples(vad);
    int n = 0;
    int64_t us = 0, lo = INT64_MAX, hi = 0;

    for (long pos = 0; pos + chunk <= n_samples; pos += chunk) {
        memcpy(s_chunk, pcm_start + 2 * pos, (size_t)chunk * sizeof(int16_t));
        const int64_t t0 = esp_timer_get_time();
        const int got = kilovad_process(vad, s_chunk, &scores[n]);
        if (got) {
            const int64_t t = esp_timer_get_time() - t0;
            us += t;
            lo = t < lo ? t : lo;
            hi = t > hi ? t : hi;
            n++;
        }
    }
    printf("KV run hop %d accel %d kernels %s decisions %d us %" PRId64 " min_us %" PRId64 " max_us %" PRId64
           " heap %u\n", hop, accel, kilovad_kernels_name(), n, us, n ? lo : 0, hi, (unsigned)heap);
    for (int i = 0; i < n; i += 16) {
        printf("KV s %d %d", hop, accel);
        for (int j = i; j < n && j < i + 16; j++) {
            printf(" %08" PRIx32, (uint32_t)scores[j]);
        }
        printf("\n");
    }
    kilovad_destroy(vad);
}

static void run_vadn(int hop, vad_mode_t mode, long n_samples)
{
    char name[24];
    snprintf(name, sizeof(name), "kilovad_hop%d", hop);
    const esp_vadn_iface_t *vadn = &kilovad_vadn_iface;
    model_iface_data_t *m = vadn->create(name, mode, 1, 128, 1000);
    const int chunk = vadn->get_samp_chunksize(m);

    printf("KV v %d %d ", hop, (int)mode);
    for (long pos = 0; pos + chunk <= n_samples; pos += chunk) {
        memcpy(s_chunk, pcm_start + 2 * pos, (size_t)chunk * sizeof(int16_t));
        putchar(vadn->detect(m, s_chunk) == VAD_SPEECH ? '1' : '0');
    }
    printf("\n");
    vadn->destroy(m);
}

/* time of the stages of one decision, summed over the recording, for a chunk of `hop` frames */
static void run_profile(int hop, long n_samples)
{
    kv_fe_t *fe = heap_caps_aligned_calloc(16, 1, sizeof(kv_fe_t), MALLOC_CAP_DEFAULT);
    kv_net_t *net = heap_caps_aligned_calloc(16, 1, sizeof(kv_net_t), MALLOC_CAP_DEFAULT);
    int16_t *feat = heap_caps_aligned_calloc(16, 1, KV_NFRAMES * KV_NMEL * sizeof(int16_t), MALLOC_CAP_DEFAULT);
    const int chunk = hop * KV_HOP;
    int64_t t_push = 0, t_feat = 0, t_net_c = 0, t_net_acc = 0;
    int n = 0, chunks = 0;
    volatile int32_t sink = 0;

    kilovad_use_accel(0);
    const kv_kernels_t *kc = kv_kernels();
    kilovad_use_accel(1);
    const kv_kernels_t *ka = kv_kernels();
    for (long pos = 0; pos + chunk <= n_samples; pos += chunk) {
        memcpy(s_chunk, pcm_start + 2 * pos, (size_t)chunk * sizeof(int16_t));
        int64_t t0 = esp_timer_get_time();
        kv_fe_push(fe, s_chunk, chunk);
        int64_t t1 = esp_timer_get_time();
        t_push += t1 - t0;
        chunks++;
        if (pos + chunk < KV_WIN) {
            continue;
        }
        kv_fe_features(fe, feat);
        t0 = esp_timer_get_time();
        t_feat += t0 - t1;
        sink += kv_net_forward(net, kc, feat);
        t1 = esp_timer_get_time();
        t_net_c += t1 - t0;
        sink += kv_net_forward(net, ka, feat);
        t_net_acc += esp_timer_get_time() - t1;
        n++;
    }
    printf("KV prof hop %d decisions %d chunks %d push_us %" PRId64 " features_us %" PRId64 " net_c_us %" PRId64
           " net_acc_us %" PRId64 "\n", hop, n, chunks, t_push, t_feat, t_net_c, t_net_acc);
    heap_caps_free(feat);
    heap_caps_free(net);
    heap_caps_free(fe);
}

#if KV_FLOAT_FE
#include "ref_fft.h"

/* The FFT kernel of the front end next to a plain C FFT, on the same input and the same table. */
static void run_fft_check(void)
{
    static float a[KV_NFFT] KV_ALIGN, c[KV_NFFT] KV_ALIGN;
    const int16_t *pcm = (const int16_t *)pcm_start;
    int differ = 0;
    int64_t t_a = 0, t_c = 0;

    for (int f = 0; f < 2; f++) {
        for (int i = 0; i < KV_NFFT; i++) {
            a[i] = c[i] = (float)pcm[16000 + 40000 * f + i];
        }
        int64_t t0 = esp_timer_get_time();
        kv_fe_fft(a);
        int64_t t1 = esp_timer_get_time();
        kv_ref_fft256(c, kv_fft_w);
        t_c += esp_timer_get_time() - t1;
        t_a += t1 - t0;
        for (int kind = 0; kind < 2; kind++) {
            const float *v = kind ? c : a;
            for (int i = 0; i < KV_NFFT; i++) {
                uint32_t u;
                memcpy(&u, &v[i], sizeof(u));
                if (i % 16 == 0) {
                    printf("KV f %d %c", f, kind ? 'c' : 'a');
                }
                printf(" %08" PRIx32 "%s", u, i % 16 == 15 ? "\n" : "");
            }
        }
        for (int i = 0; i < KV_NFFT; i++) {
            differ += memcmp(&a[i], &c[i], sizeof(float)) != 0;
        }
    }
    printf("KV fft kernel_us %" PRId64 " c_us %" PRId64 " words %d differ %d\n", t_a, t_c, 2 * KV_NFFT, differ);

    /* the same two FFTs as a timing: the first calls above also pay for cold caches */
    enum { CALLS = 64 };
    t_a = t_c = 0;
    for (int n = 0; n < 2 * CALLS; n++) {
        for (int i = 0; i < KV_NFFT; i++) {
            a[i] = (float)pcm[16000 + 40 * n + i];
        }
        const int64_t t0 = esp_timer_get_time();
        if (n & 1) {
            kv_ref_fft256(a, kv_fft_w);
            t_c += esp_timer_get_time() - t0;
        } else {
            kv_fe_fft(a);
            t_a += esp_timer_get_time() - t0;
        }
    }
    printf("KV fftbench calls %d kernel_us %" PRId64 " c_us %" PRId64 "\n", CALLS, t_a, t_c);
}
#endif

#define KV_STR2(x) #x
#define KV_STR(x) KV_STR2(x)

/* what the time figures depend on, so that they can be quoted */
static void print_system(void)
{
    esp_chip_info_t chip;

    esp_chip_info(&chip);
    printf("KV sys idf %s chip %s rev %d.%d cores %d cpu_hz %d tick_hz %d priority %d core %d\n",
           esp_get_idf_version(), CONFIG_IDF_TARGET, chip.revision / 100, chip.revision % 100, (int)chip.cores,
           esp_clk_cpu_freq(), (int)configTICK_RATE_HZ, (int)uxTaskPriorityGet(NULL), (int)xPortGetCoreID());
    /* The cycle counter against esp_timer, which does not run from the CPU clock: wait for a fifth of a second
     * of cycles at the configured frequency and see how long that was.  The loop polls the counter and not the
     * timer (a timer read is slow in an emulator) and gives up if the counter does not move. */
    const uint32_t want = (uint32_t)esp_clk_cpu_freq() / 5;
    const int64_t t0 = esp_timer_get_time();
    const esp_cpu_cycle_count_t c0 = esp_cpu_get_cycle_count();
    esp_cpu_cycle_count_t c1 = c0;
    for (uint32_t guard = 0; guard < 100000000u && (uint32_t)(c1 - c0) < want; guard++) {
        c1 = esp_cpu_get_cycle_count();
    }
    const int64_t t1 = esp_timer_get_time();
    printf("KV clock cycles %" PRIu32 " us %" PRId64 "\n", (uint32_t)(c1 - c0), t1 - t0);
    printf("KV cfg optimisation "
#if CONFIG_COMPILER_OPTIMIZATION_PERF
           "O2"
#elif CONFIG_COMPILER_OPTIMIZATION_SIZE
           "Os"
#else
           "Og"
#endif
#ifdef CONFIG_ESPTOOLPY_FLASHMODE
           " flash " CONFIG_ESPTOOLPY_FLASHMODE " " CONFIG_ESPTOOLPY_FLASHFREQ
#endif
#ifdef CONFIG_ESP32S3_INSTRUCTION_CACHE_SIZE
           " icache " KV_STR(CONFIG_ESP32S3_INSTRUCTION_CACHE_SIZE) " bytes " KV_STR(CONFIG_ESP32S3_ICACHE_ASSOCIATED_WAYS)
           " ways line " KV_STR(CONFIG_ESP32S3_INSTRUCTION_CACHE_LINE_SIZE)
           " dcache " KV_STR(CONFIG_ESP32S3_DATA_CACHE_SIZE) " bytes " KV_STR(CONFIG_ESP32S3_DCACHE_ASSOCIATED_WAYS)
           " ways line " KV_STR(CONFIG_ESP32S3_DATA_CACHE_LINE_SIZE)
#endif
#ifdef CONFIG_CACHE_L2_CACHE_SIZE
           " l2cache " KV_STR(CONFIG_CACHE_L2_CACHE_SIZE) " bytes line " KV_STR(CONFIG_CACHE_L2_CACHE_LINE_SIZE)
#endif
           "\n");
}

void app_main(void)
{
    const long n_samples = (long)(pcm_end - pcm_start) / 2;
    int32_t *scores = malloc((size_t)(n_samples / KILOVAD_FRAME_SAMPLES + 1) * sizeof(int32_t));

    /* time for the host to open the console after a reset (the chip's own USB port may enumerate again) */
    vTaskDelay(pdMS_TO_TICKS(1500));
    printf("KV begin\n");
    print_system();
    printf("KV samples %ld\n", n_samples);
    printf("KV selftest %d kernels %s\n", kilovad_selftest(), kilovad_kernels_name());
    printf("KV frontend %s\n", kilovad_frontend_name());
#if KV_FLOAT_FE
    run_fft_check();
#endif
    for (int hop = 1; hop <= 5; hop += 2) {
        for (int accel = 0; accel <= 1; accel++) {
            run_scores(hop, accel, scores, n_samples);
        }
    }
    kilovad_use_accel(1);
    run_vadn(3, VAD_MODE_1, n_samples);
    run_profile(1, n_samples);
    run_profile(3, n_samples);
    run_profile(5, n_samples);
    free(scores);
    printf("KV done\n");
}
