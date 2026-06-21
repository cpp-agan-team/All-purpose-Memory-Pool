#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

static int is_aligned(void* ptr, size_t alignment) {
    return ((uintptr_t)ptr % alignment) == 0;
}

static int fail(int code, const char* message) {
    fprintf(stderr, "libc_preload_fork_smoke failure: %s\n", message);
    return code;
}

static void child_allocations(void) {
    void* raw = malloc(96);
    if (raw == NULL) {
        _exit(11);
    }
    memset(raw, 0x5A, 96);
    free(raw);

    unsigned char* zeroed = (unsigned char*)calloc(4, 16);
    if (zeroed == NULL) {
        _exit(12);
    }
    for (size_t index = 0; index < 64; ++index) {
        if (zeroed[index] != 0) {
            _exit(13);
        }
    }
    free(zeroed);

    void* aligned = aligned_alloc(64, 128);
    if (aligned == NULL || !is_aligned(aligned, 64)) {
        _exit(14);
    }
    free(aligned);

#if !defined(_WIN32)
    void* posix_aligned = NULL;
    if (posix_memalign(&posix_aligned, 128, 80) != 0 || posix_aligned == NULL ||
        !is_aligned(posix_aligned, 128)) {
        _exit(15);
    }
    free(posix_aligned);
#endif

    _exit(0);
}

int main(void) {
    void* parent = malloc(32);
    if (parent == NULL) {
        return fail(1, "parent malloc should initialize preload allocator");
    }
    memset(parent, 0xA5, 32);

    pid_t child = fork();
    if (child < 0) {
        free(parent);
        return fail(2, "fork should succeed under LD_PRELOAD");
    }
    if (child == 0) {
        child_allocations();
    }

    int status = 0;
    if (waitpid(child, &status, 0) != child) {
        free(parent);
        return fail(3, "waitpid should observe fork child");
    }
    free(parent);

    if (!WIFEXITED(status)) {
        return fail(4, "fork child should exit normally");
    }
    if (WEXITSTATUS(status) != 0) {
        return fail(5, "fork child allocations should succeed under LD_PRELOAD");
    }

    printf("libc_preload_fork=ok\n");
    return 0;
}
