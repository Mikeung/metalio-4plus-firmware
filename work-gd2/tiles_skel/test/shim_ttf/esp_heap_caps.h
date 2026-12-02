#pragma once
#include <stdlib.h>
#define MALLOC_CAP_SPIRAM (1u << 10)
#define MALLOC_CAP_8BIT (1u << 2)
#define MALLOC_CAP_INTERNAL (1u << 11)
#define MALLOC_CAP_DEFAULT (1u << 0)
static inline void *heap_caps_malloc(size_t n, unsigned caps) {
    (void)caps;
    return malloc(n);
}
static inline void *heap_caps_realloc(void *p, size_t n, unsigned caps) {
    (void)caps;
    return realloc(p, n);
}
static inline void heap_caps_free(void *p) { free(p); }
