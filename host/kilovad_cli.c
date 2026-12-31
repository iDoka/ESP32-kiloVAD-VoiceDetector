/*
 * SPDX-FileCopyrightText: 2026 Dmitry Murzinov
 *
 * SPDX-License-Identifier: MIT
 */
/*
 * kilovad_cli.c -- run the C core on raw audio on the host, for the comparison with the Python model.
 *
 *   kilovad_cli scores HOP_FRAMES IN.pcm OUT.i32
 *       IN.pcm: 16-bit little-endian mono at 16 kHz.  OUT.i32: one int32 score per decision.
 *   kilovad_cli vadn HOP_FRAMES MODE MIN_SPEECH_MS MIN_NOISE_MS IN.pcm OUT.u8
 *       the same audio through the esp-sr shaped interface; OUT.u8: one state (0 / 1) per chunk.
 *   kilovad_cli info
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "kilovad.h"
#include "kilovad_vadn.h"

static int16_t *read_pcm(const char *path, long *n)
{
    FILE *f = fopen(path, "rb");
    if (f == NULL) {
        perror(path);
        exit(2);
    }
    fseek(f, 0, SEEK_END);
    *n = ftell(f) / 2;
    fseek(f, 0, SEEK_SET);
    int16_t *buf = malloc((size_t)(*n > 0 ? *n : 1) * sizeof(int16_t));
    if (buf == NULL || fread(buf, sizeof(int16_t), (size_t)*n, f) != (size_t)*n) {
        fprintf(stderr, "cannot read %s\n", path);
        exit(2);
    }
    fclose(f);
    return buf;
}

int main(int argc, char **argv)
{
    if (argc == 2 && strcmp(argv[1], "info") == 0) {
        printf("front end: %s\nkernels: %s\nselftest: %d\n", kilovad_frontend_name(), kilovad_kernels_name(),
               kilovad_selftest());
        return 0;
    }
    if (argc == 5 && strcmp(argv[1], "scores") == 0) {
        long n;
        int16_t *pcm = read_pcm(argv[3], &n);
        kilovad_t *vad = kilovad_create(atoi(argv[2]));
        FILE *out = fopen(argv[4], "wb");
        if (vad == NULL || out == NULL) {
            fprintf(stderr, "bad arguments\n");
            return 2;
        }
        const int chunk = kilovad_chunk_samples(vad);
        for (long pos = 0; pos + chunk <= n; pos += chunk) {
            int32_t score;
            if (kilovad_process(vad, pcm + pos, &score)) {
                fwrite(&score, sizeof(score), 1, out);
            }
        }
        fclose(out);
        kilovad_destroy(vad);
        free(pcm);
        return 0;
    }
    if (argc == 8 && strcmp(argv[1], "vadn") == 0) {
        long n;
        int16_t *pcm = read_pcm(argv[6], &n);
        const esp_vadn_iface_t *vadn = &kilovad_vadn_iface;
        char name[32];
        snprintf(name, sizeof(name), "kilovad_hop%d", atoi(argv[2]));
        model_iface_data_t *m = vadn->create(name, (vad_mode_t)atoi(argv[3]), 1, atoi(argv[4]), atoi(argv[5]));
        FILE *out = fopen(argv[7], "wb");
        if (m == NULL || out == NULL) {
            fprintf(stderr, "bad arguments\n");
            return 2;
        }
        const int chunk = vadn->get_samp_chunksize(m);
        for (long pos = 0; pos + chunk <= n; pos += chunk) {
            const unsigned char state = (unsigned char)vadn->detect(m, pcm + pos);
            fwrite(&state, 1, 1, out);
        }
        fclose(out);
        vadn->destroy(m);
        free(pcm);
        return 0;
    }
    fprintf(stderr, "usage: see the comment at the top of kilovad_cli.c\n");
    return 2;
}
