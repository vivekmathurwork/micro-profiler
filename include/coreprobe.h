/*
 * coreprobe.h: lets a program publish its state to the coreprobe monitor.
 *
 * Header only, for C11 and C++11 or later, with GCC or Clang. Nothing to link.
 *
 *     #include "coreprobe.h"
 *
 *     coreprobe_phase(1);         // entering phase 1
 *     coreprobe_value(items);     // any 64-bit number worth plotting
 *     coreprobe_pause();          // stop recording, e.g. around a network call
 *     coreprobe_resume();
 *     coreprobe_done();           // the interesting part is over
 *
 * An update is a handful of ordinary stores: no locks and no system calls. The
 * first call maps the shared memory, so make it before any timed section.
 *
 * Outside coreprobe the calls write to a private dummy struct, so a program
 * can keep them in place and still run on its own.
 *
 * Rule: only one thread of one process may publish at a time.
 */
#ifndef COREPROBE_H
#define COREPROBE_H

#include <stdint.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <sys/stat.h>

#define COREPROBE_FD_ENV "COREPROBE_SHM_FD"
#define COREPROBE_MAGIC UINT32_C(0x43505242) /* "CPRB" */
#define COREPROBE_ABI_VERSION UINT32_C(1)

#ifdef __cplusplus
extern "C" {
#endif

enum {
    COREPROBE_INIT = 0,
    COREPROBE_RUNNING = 1,
    COREPROBE_PAUSED = 2,
    COREPROBE_DONE = 3
};

/*
 * The shared memory layout. The mutable fields sit together on one cache line.
 * The padding keeps that line away from everything else, including the
 * neighbouring line that Intel's prefetcher fetches with it.
 */
struct coreprobe_shared {
    uint32_t magic;
    uint32_t abi_version;
    uint8_t pad0[120];

    uint64_t sequence; /* odd while an update is in progress */
    int64_t value;
    uint32_t phase;
    uint32_t status;
    uint8_t pad1[104];
};

#ifdef __cplusplus
static_assert(sizeof(struct coreprobe_shared) == 256, "unexpected shared memory layout");
#else
_Static_assert(sizeof(struct coreprobe_shared) == 256, "unexpected shared memory layout");
#endif

/* Weak, so that every source file of a program shares one pointer. */
__attribute__((weak)) struct coreprobe_shared coreprobe_private_dummy;
__attribute__((weak)) struct coreprobe_shared *coreprobe_private_target;

static inline struct coreprobe_shared *coreprobe_private_attach(void) {
    struct coreprobe_shared *target = &coreprobe_private_dummy;
    const char *text = getenv(COREPROBE_FD_ENV);
    if (text != NULL) {
        const int fd = atoi(text);
        struct stat info;
        if (fstat(fd, &info) == 0 && info.st_size >= (off_t)sizeof(struct coreprobe_shared)) {
            void *memory = mmap(NULL, sizeof(struct coreprobe_shared), PROT_READ | PROT_WRITE,
                                MAP_SHARED, fd, 0);
            if (memory != MAP_FAILED) {
                struct coreprobe_shared *shared = (struct coreprobe_shared *)memory;
                if (shared->magic == COREPROBE_MAGIC &&
                    shared->abi_version == COREPROBE_ABI_VERSION) {
                    target = shared;
                } else {
                    munmap(memory, sizeof(struct coreprobe_shared));
                }
            }
        }
    }
    coreprobe_private_target = target;
    return target;
}

static inline struct coreprobe_shared *coreprobe_private_get(void) {
    struct coreprobe_shared *target = coreprobe_private_target;
    return __builtin_expect(target != NULL, 1) ? target : coreprobe_private_attach();
}

/* A sequence lock, writer side. The writer never waits for the reader. */
static inline void coreprobe_private_begin(struct coreprobe_shared *s) {
    const uint64_t sequence = __atomic_load_n(&s->sequence, __ATOMIC_RELAXED);
    __atomic_store_n(&s->sequence, sequence + 1, __ATOMIC_RELAXED);
    __atomic_thread_fence(__ATOMIC_RELEASE);
}

static inline void coreprobe_private_end(struct coreprobe_shared *s) {
    const uint64_t sequence = __atomic_load_n(&s->sequence, __ATOMIC_RELAXED);
    __atomic_store_n(&s->sequence, sequence + 1, __ATOMIC_RELEASE);
}

static inline void coreprobe_private_status(uint32_t status) {
    struct coreprobe_shared *s = coreprobe_private_get();
    coreprobe_private_begin(s);
    __atomic_store_n(&s->status, status, __ATOMIC_RELAXED);
    coreprobe_private_end(s);
}

/* Returns 1 when a coreprobe monitor is attached, otherwise 0. */
static inline int coreprobe_attached(void) {
    return coreprobe_private_get() != &coreprobe_private_dummy;
}

/* Publishes a phase and a value together. The monitor never sees half of it. */
static inline void coreprobe_update(uint32_t phase, int64_t value) {
    struct coreprobe_shared *s = coreprobe_private_get();
    coreprobe_private_begin(s);
    __atomic_store_n(&s->phase, phase, __ATOMIC_RELAXED);
    __atomic_store_n(&s->value, value, __ATOMIC_RELAXED);
    coreprobe_private_end(s);
}

static inline void coreprobe_phase(uint32_t phase) {
    struct coreprobe_shared *s = coreprobe_private_get();
    coreprobe_private_begin(s);
    __atomic_store_n(&s->phase, phase, __ATOMIC_RELAXED);
    coreprobe_private_end(s);
}

static inline void coreprobe_value(int64_t value) {
    struct coreprobe_shared *s = coreprobe_private_get();
    coreprobe_private_begin(s);
    __atomic_store_n(&s->value, value, __ATOMIC_RELAXED);
    coreprobe_private_end(s);
}

/* Recording stops until coreprobe_resume(). Limits still apply. */
static inline void coreprobe_pause(void) { coreprobe_private_status(COREPROBE_PAUSED); }
static inline void coreprobe_resume(void) { coreprobe_private_status(COREPROBE_RUNNING); }

/* Recording stops for good. Limits still apply until the program exits. */
static inline void coreprobe_done(void) { coreprobe_private_status(COREPROBE_DONE); }

#ifdef __cplusplus
}
#endif

#endif /* COREPROBE_H */
