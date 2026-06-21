#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if !defined(_WIN32)
size_t malloc_usable_size(void* ptr);
void* reallocarray(void* ptr, size_t count, size_t size);
#endif

static int is_aligned(void* ptr, size_t alignment) {
    return ((uintptr_t)ptr % alignment) == 0;
}

static int fail(int code, const char* message) {
    fprintf(stderr, "libc_preload_smoke failure: %s\n", message);
    return code;
}

int main(void) {
    void* raw = malloc(48);
    if (raw == NULL) {
        return fail(1, "malloc should return storage under LD_PRELOAD");
    }
#if !defined(_WIN32)
    if (malloc_usable_size(raw) < 48) {
        return fail(10, "malloc_usable_size should see preload allocation");
    }
#endif
    memset(raw, 0xA5, 48);
    free(raw);

    unsigned char* zeroed = (unsigned char*)calloc(8, 4);
    if (zeroed == NULL) {
        return fail(2, "calloc should return storage under LD_PRELOAD");
    }
    for (size_t index = 0; index < 32; ++index) {
        if (zeroed[index] != 0) {
            return fail(3, "calloc should zero-fill storage under LD_PRELOAD");
        }
    }
    free(zeroed);

    unsigned char* data = (unsigned char*)malloc(8);
    if (data == NULL) {
        return fail(4, "realloc source allocation should succeed under LD_PRELOAD");
    }
    for (size_t index = 0; index < 8; ++index) {
        data[index] = (unsigned char)(index + 1);
    }

    unsigned char* grown = (unsigned char*)realloc(data, 64);
    if (grown == NULL) {
        return fail(5, "realloc grow should succeed under LD_PRELOAD");
    }
    for (size_t index = 0; index < 8; ++index) {
        if (grown[index] != (unsigned char)(index + 1)) {
            return fail(6, "realloc grow should preserve prefix under LD_PRELOAD");
        }
    }
    if (realloc(grown, 0) != NULL) {
        return fail(7, "realloc to zero should free and return null under LD_PRELOAD");
    }

#if !defined(_WIN32)
    unsigned char* array = (unsigned char*)malloc(8);
    if (array == NULL) {
        return fail(11, "reallocarray source allocation should succeed under LD_PRELOAD");
    }
    for (size_t index = 0; index < 8; ++index) {
        array[index] = (unsigned char)(index + 9);
    }
    unsigned char* bigger = (unsigned char*)reallocarray(array, 16, 4);
    if (bigger == NULL) {
        return fail(12, "reallocarray grow should succeed under LD_PRELOAD");
    }
    for (size_t index = 0; index < 8; ++index) {
        if (bigger[index] != (unsigned char)(index + 9)) {
            return fail(13, "reallocarray grow should preserve prefix under LD_PRELOAD");
        }
    }
    free(bigger);
#endif

    void* aligned = aligned_alloc(64, 128);
    if (aligned == NULL || !is_aligned(aligned, 64)) {
        return fail(8, "aligned_alloc should honor alignment under LD_PRELOAD");
    }
    free(aligned);

#if !defined(_WIN32)
    void* posix_aligned = NULL;
    if (posix_memalign(&posix_aligned, 128, 80) != 0 || posix_aligned == NULL ||
        !is_aligned(posix_aligned, 128)) {
        return fail(9, "posix_memalign should honor alignment under LD_PRELOAD");
    }
    free(posix_aligned);
#endif

    printf("libc_preload=ok\n");
    return 0;
}
