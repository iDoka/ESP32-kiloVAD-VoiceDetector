/*
 * SPDX-FileCopyrightText: 2026 Dmitry Murzinov
 *
 * SPDX-License-Identifier: MIT
 */
/*
 * kilovad_port.h -- the few things that differ between ESP-IDF and a hosted build (the host tests).
 */
#pragma once

#include <stddef.h>
#include <string.h>

#if defined(ESP_PLATFORM)

#include "sdkconfig.h"
#include "esp_heap_caps.h"

/* zeroed, 16-byte aligned (the vector loads and stores of the ESP32-S3 need it); internal RAM first, so that a
   build with external RAM does not move the state of the detector there */
static inline void *kv_alloc(size_t n)
{
    void *p = heap_caps_aligned_calloc(16, 1, n, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);

    return p != NULL ? p : heap_caps_aligned_calloc(16, 1, n, MALLOC_CAP_DEFAULT);
}

static inline void kv_free(void *p)
{
    heap_caps_free(p);
}

#else

#include <stdlib.h>

static inline void *kv_alloc(size_t n)
{
    void *p = NULL;

    if (posix_memalign(&p, 16, n) != 0) {
        return NULL;
    }
    memset(p, 0, n);
    return p;
}

static inline void kv_free(void *p)
{
    free(p);
}

#endif
