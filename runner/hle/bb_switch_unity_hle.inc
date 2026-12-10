// SPDX-License-Identifier: GPL-2.0-or-later
// Additional PS4 libkernel / libScePosix / libkernel_unity HLE exports
// required for Unity 2022 LTS (God of War: Sons of Sparta — CUSA57767).

#include <pthread.h>
#include <sys/stat.h>
#include <time.h>
#include "bb_switch_cpu.h"
#include "../sync/bb_futex.h"

static pthread_mutex_t sos_once_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t sos_once_cond = PTHREAD_COND_INITIALIZER;

static int sos_pthread_once(volatile uint32_t *once_control, uintptr_t init_routine)
{
    if (!once_control) return 22; // EINVAL
    if (__atomic_load_n(once_control, __ATOMIC_ACQUIRE) == 2u) return 0;
    pthread_mutex_lock(&sos_once_lock);
    while (__atomic_load_n(once_control, __ATOMIC_ACQUIRE) == 1u) {
        pthread_cond_wait(&sos_once_cond, &sos_once_lock);
    }
    if (__atomic_load_n(once_control, __ATOMIC_ACQUIRE) == 0u) {
        __atomic_store_n(once_control, 1u, __ATOMIC_RELEASE);
        pthread_mutex_unlock(&sos_once_lock);
        if (init_routine) bb_switch_cpu_call(init_routine, 0, NULL);
        pthread_mutex_lock(&sos_once_lock);
        __atomic_store_n(once_control, 2u, __ATOMIC_RELEASE);
        pthread_cond_broadcast(&sos_once_cond);
    }
    pthread_mutex_unlock(&sos_once_lock);
    return 0;
}

enum { SOS_PTHREAD_KEY_MAX = 256 };
static pthread_mutex_t sos_key_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_key_t sos_keys[SOS_PTHREAD_KEY_MAX];
static uint8_t sos_key_used[SOS_PTHREAD_KEY_MAX];

static void sos_set_thread_dtors(uintptr_t fn) { (void)fn; }
static void sos_set_thread_atexit_count(uintptr_t fn) { (void)fn; }
static void sos_set_thread_atexit_report(uintptr_t fn) { (void)fn; }
static void sos_pthread_cxa_finalize(uintptr_t dso) { (void)dso; }

static int sos_pthread_key_create(int32_t *out_key, uintptr_t destructor)
{
    (void)destructor;
    if (!out_key) return 22; // EINVAL
    pthread_mutex_lock(&sos_key_lock);
    for (int32_t i = 0; i < SOS_PTHREAD_KEY_MAX; ++i) {
        if (!sos_key_used[i]) {
            if (pthread_key_create(&sos_keys[i], NULL) == 0) {
                sos_key_used[i] = 1;
                *out_key = i;
                pthread_mutex_unlock(&sos_key_lock);
                return 0;
            }
            break;
        }
    }
    pthread_mutex_unlock(&sos_key_lock);
    return 11; // EAGAIN
}

static int sos_pthread_key_delete(int32_t key)
{
    if (key < 0 || key >= SOS_PTHREAD_KEY_MAX) return 22;
    pthread_mutex_lock(&sos_key_lock);
    if (sos_key_used[key]) {
        pthread_key_delete(sos_keys[key]);
        sos_key_used[key] = 0;
        pthread_mutex_unlock(&sos_key_lock);
        return 0;
    }
    pthread_mutex_unlock(&sos_key_lock);
    return 22;
}

static int sos_pthread_setspecific(int32_t key, void *value)
{
    if (key < 0 || key >= SOS_PTHREAD_KEY_MAX || !sos_key_used[key]) return 22;
    return pthread_setspecific(sos_keys[key], value);
}

static void *sos_pthread_getspecific(int32_t key)
{
    if (key < 0 || key >= SOS_PTHREAD_KEY_MAX || !sos_key_used[key]) return NULL;
    return pthread_getspecific(sos_keys[key]);
}

static int sos_kernel_is_neo_mode(void) { return 0; }
static int sos_kernel_get_cpumode(void) { return 0; }
static int sos_kernel_get_cpumode_game(void) { return 0; }

static int sos_kernel_get_sdk_version(int32_t *out_ver)
{
    if (out_ver) *out_ver = 0x05050000;
    return 0;
}

static int sos_kernel_get_process_name(char *out)
{
    if (out) snprintf(out, 32, "eboot.bin");
    return 0;
}

static const char *sos_kernel_get_sandbox_word(void)
{
    static const char word[] = "0000000000";
    return word;
}

static int sos_kernel_noop_ok(void) { return 0; }
static int sos_kernel_install_exception_handler(int signum, uintptr_t handler)
{
    fprintf(stderr, "GC_EXC: InstallExceptionHandler(sig=%d, handler=%#llx)\n",
            signum, (unsigned long long)handler);
    return 0;
}
static int sos_kernel_raise_exception(uintptr_t thread, int signum)
{
    static uint32_t raise_count = 0;
    uint32_t c = __atomic_add_fetch(&raise_count, 1, __ATOMIC_RELAXED);
    if (c <= 10 || (c % 50) == 0) {
        fprintf(stderr, "GC_EXC: RaiseException #%u (thread=%#llx, sig=%d) -> ESRCH\n",
                c, (unsigned long long)thread, signum);
    }
    return (int)0x80020003u; /* SCE_KERNEL_ERROR_ESRCH */
}
static int sos_getpid(void) { return 1; }
static uintptr_t sos_signal_stub(int sig, uintptr_t handler) { (void)sig; (void)handler; return 0; }

static int sos_nanosleep(const struct timespec *req, struct timespec *rem)
{
    if (!req) return -1;
    return nanosleep(req, rem);
}

static unsigned int sos_kernel_sleep(unsigned int seconds)
{
    struct timespec ts = { .tv_sec = (time_t)seconds, .tv_nsec = 0 };
    nanosleep(&ts, NULL);
    return 0;
}

static int sos_pthread_getname(uintptr_t tid, char *out)
{
    (void)tid;
    if (out) snprintf(out, 32, "thread");
    return 0;
}

static int sos_convert_time(int64_t t, int64_t *out, void *st, uint64_t *dst_sec)
{
    if (out) { *out = t; note_write(out, sizeof(*out)); }
    if (st) {
        struct { int64_t t; uint32_t west_sec; uint32_t dst_sec; } ts = { t, 0, 0 };
        memcpy(st, &ts, sizeof(ts));
        note_write(st, sizeof(ts));
    }
    if (dst_sec) { *dst_sec = 0; note_write(dst_sec, sizeof(*dst_sec)); }
    return 0;
}

static int sos_convert_local_to_utc(int64_t t, int64_t tz_off, int64_t *out, void *st, uint64_t *dst_sec)
{
    (void)tz_off;
    return sos_convert_time(t, out, st, dst_sec);
}

static uintptr_t sos_return_null(void) { return 0; }

static int sos_libc_heap_get_trace_info(void *out)
{
    if (out) memset(out, 0, 8);
    return 0;
}

static int sos_discmap_block_range(char *path, int64_t offset, int64_t nbytes,
                                   int *flags, int *ret1, int *ret2)
{
    (void)path; (void)offset; (void)nbytes;
    if (flags) *flags = 0;
    if (ret1) *ret1 = 0;
    if (ret2) *ret2 = 0;
    return 0;
}

// ---- Time / TSC / UUID / System / UserService ----
static uint64_t sos_get_tsc_freq(void) { return 1600000000ULL; }

static uint64_t sos_get_process_time_counter_freq(void) { return 1000000000ULL; }

static uint64_t sos_get_process_time_counter(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

static int sos_uuid_create(uint8_t *out)
{
    if (!out) return (int)0x80020016u;
    uint64_t t = sos_get_process_time_counter();
    for (int i = 0; i < 16; ++i) {
        t = t * 6364136223846793005ULL + 1442695040888963407ULL;
        out[i] = (uint8_t)(t >> 32);
    }
    out[6] = (uint8_t)((out[6] & 0x0F) | 0x40);
    out[8] = (uint8_t)((out[8] & 0x3F) | 0x80);
    return 0;
}

static int sos_pthread_getthreadid(void)
{
    return (int)((uintptr_t)pthread_self() & 0x7FFFFFFF);
}

static int sos_user_get_color(int32_t user_id, int32_t *color)
{
    (void)user_id;
    if (color) *color = 0;
    return 0;
}

static int sos_system_safe_area(float *ratio)
{
    if (ratio) *ratio = 1.0f;
    return 0;
}

static int sos_system_param_string(int32_t param_id, char *buf, size_t max_size)
{
    (void)param_id;
    if (buf && max_size) snprintf(buf, max_size, "Player");
    return 0;
}

// ---- PS4 EventFlag (used by Unity job/render threads) ----
#define SOS_EF_MAX 512
typedef struct {
    int inited;
    int used;
    int refs;
    pthread_mutex_t lock;
    pthread_cond_t cond;
    uint64_t pattern;
    int canceled;
} SosEventFlag;

static SosEventFlag sos_ef_pool[SOS_EF_MAX];
static int sos_ef_cursor = 0;
static pthread_mutex_t sos_ef_pool_lock = PTHREAD_MUTEX_INITIALIZER;

static SosEventFlag *sos_ef_acquire(SosEventFlag *ef)
{
    const uintptr_t p = (uintptr_t)ef;
    const uintptr_t lo = (uintptr_t)&sos_ef_pool[0];
    const uintptr_t hi = (uintptr_t)&sos_ef_pool[SOS_EF_MAX];
    if (p < lo || p >= hi || ((p - lo) % sizeof(SosEventFlag)) != 0)
        return NULL;
    pthread_mutex_lock(&sos_ef_pool_lock);
    if (!ef->used) {
        pthread_mutex_unlock(&sos_ef_pool_lock);
        return NULL;
    }
    __atomic_fetch_add(&ef->refs, 1, __ATOMIC_ACQ_REL);
    pthread_mutex_unlock(&sos_ef_pool_lock);
    return ef;
}

static void sos_ef_release(SosEventFlag *ef)
{
    if (ef) __atomic_fetch_sub(&ef->refs, 1, __ATOMIC_RELEASE);
}

static int sos_ef_create(SosEventFlag **out_ef, const char *name, uint32_t attr,
                         uint64_t init_pattern, const void *opt)
{
    (void)name; (void)attr; (void)opt;
    if (!out_ef) return (int)0x80020016u;
    pthread_mutex_lock(&sos_ef_pool_lock);
    SosEventFlag *ef = NULL;
    for (int k = 0; k < SOS_EF_MAX; ++k) {
        int idx = (sos_ef_cursor + k) % SOS_EF_MAX;
        SosEventFlag *cand = &sos_ef_pool[idx];
        if (!cand->used && __atomic_load_n(&cand->refs, __ATOMIC_ACQUIRE) == 0) {
            ef = cand;
            sos_ef_cursor = (idx + 1) % SOS_EF_MAX;
            if (!ef->inited) {
                pthread_mutex_init(&ef->lock, NULL);
                pthread_cond_init(&ef->cond, NULL);
                ef->inited = 1;
            }
            pthread_mutex_lock(&ef->lock);
            ef->pattern = init_pattern;
            ef->canceled = 0;
            pthread_mutex_unlock(&ef->lock);
            ef->used = 1;
            break;
        }
    }
    pthread_mutex_unlock(&sos_ef_pool_lock);
    if (!ef) return (int)0x8002000cu;
    *out_ef = ef;
    return 0;
}

static int sos_ef_delete(SosEventFlag *ef)
{
    SosEventFlag *e = sos_ef_acquire(ef);
    if (!e) return (int)0x80020016u;
    pthread_mutex_lock(&e->lock);
    e->canceled = 1;
    pthread_cond_broadcast(&e->cond);
    pthread_mutex_unlock(&e->lock);
    pthread_mutex_lock(&sos_ef_pool_lock);
    e->used = 0;
    pthread_mutex_unlock(&sos_ef_pool_lock);
    sos_ef_release(e);
    return 0;
}

static int sos_ef_set(SosEventFlag *ef, uint64_t bit_pattern)
{
    SosEventFlag *e = sos_ef_acquire(ef);
    if (!e) return (int)0x80020016u;
    pthread_mutex_lock(&e->lock);
    e->pattern |= bit_pattern;
    pthread_cond_broadcast(&e->cond);
    pthread_mutex_unlock(&e->lock);
    sos_ef_release(e);
    return 0;
}

static int sos_ef_clear(SosEventFlag *ef, uint64_t bit_pattern)
{
    SosEventFlag *e = sos_ef_acquire(ef);
    if (!e) return (int)0x80020016u;
    pthread_mutex_lock(&e->lock);
    e->pattern &= bit_pattern;
    pthread_mutex_unlock(&e->lock);
    sos_ef_release(e);
    return 0;
}

static int sos_ef_cancel(SosEventFlag *ef, uint64_t set_pattern, int *num_wait_threads)
{
    SosEventFlag *e = sos_ef_acquire(ef);
    if (!e) return (int)0x80020016u;
    pthread_mutex_lock(&e->lock);
    e->pattern = set_pattern;
    e->canceled = 1;
    if (num_wait_threads) *num_wait_threads = 0;
    pthread_cond_broadcast(&e->cond);
    pthread_mutex_unlock(&e->lock);
    sos_ef_release(e);
    return 0;
}

static int sos_ef_match(uint64_t cur, uint64_t want, uint32_t mode)
{
    // bit 0 = OR (0x02), else AND (0x01)
    if (mode & 0x02u) return (cur & want) != 0;
    return (cur & want) == want;
}

static int sos_ef_wait(SosEventFlag *ef, uint64_t bit_pattern, uint32_t wait_mode,
                       uint64_t *result_pat, uint32_t *timeout_us)
{
    if (!bit_pattern) return (int)0x80020016u;
    SosEventFlag *e = sos_ef_acquire(ef);
    if (!e) return (int)0x80020016u;
    pthread_mutex_lock(&e->lock);
    int rc = 0;
    struct timespec deadline = {0};
    int has_timeout = (timeout_us != NULL);
    if (has_timeout) {
        clock_gettime(CLOCK_REALTIME, &deadline);
        uint64_t ns = (uint64_t)deadline.tv_nsec + (uint64_t)(*timeout_us) * 1000ULL;
        deadline.tv_sec += (time_t)(ns / 1000000000ULL);
        deadline.tv_nsec = (long)(ns % 1000000000ULL);
    }
    while (!e->canceled && !sos_ef_match(e->pattern, bit_pattern, wait_mode)) {
        if (has_timeout) {
            int w = pthread_cond_timedwait(&e->cond, &e->lock, &deadline);
            if (w != 0) {
                if (timeout_us) *timeout_us = 0;
                rc = (int)0x8002003cu; // SCE_KERNEL_ERROR_ETIMEDOUT
                break;
            }
        } else {
            pthread_cond_wait(&e->cond, &e->lock);
        }
    }
    if (e->canceled) rc = (int)0x80020059u; // ECANCELED
    if (result_pat) *result_pat = e->pattern;
    if (rc == 0) {
        if (wait_mode & 0x10u) e->pattern = 0;            // CLEAR_ALL
        else if (wait_mode & 0x20u) e->pattern &= ~bit_pattern; // CLEAR_PAT
    }
    pthread_mutex_unlock(&e->lock);
    sos_ef_release(e);
    return rc;
}

// ---- POSIX & PS4 scePthreadSem semaphores (used by Unity IL2CPP / Boehm GC) ----
// Slots keep their pthread_mutex_t/pthread_cond_t permanently initialized once created and
// use refcounting + round-robin allocation so sem_destroy() racing with sem_post()/sem_wait()
// can never corrupt or destroy a live Horizon mutex/condvar.
#define SOS_SEM_MAX 8192
typedef struct {
    int inited;
    int used;
    int refs;
    uintptr_t guest_addr;
    pthread_mutex_t lock;
    pthread_cond_t cond;
    int32_t value;
    int32_t max_value;
} SosSem;

static SosSem sos_sem_pool[SOS_SEM_MAX];
static int sos_sem_cursor = 0;
static pthread_mutex_t sos_sem_pool_lock = PTHREAD_MUTEX_INITIALIZER;

static SosSem *sos_sem_from_ptr_locked(uintptr_t p)
{
    const uintptr_t lo = (uintptr_t)&sos_sem_pool[0];
    const uintptr_t hi = (uintptr_t)&sos_sem_pool[SOS_SEM_MAX];
    if (p >= lo && p < hi && ((p - lo) % sizeof(SosSem)) == 0) {
        SosSem *s = (SosSem *)p;
        if (s->used) return s;
    }
    return NULL;
}

static SosSem *sos_sem_acquire(SosSem **sem)
{
    if (!sem) return NULL;
    pthread_mutex_lock(&sos_sem_pool_lock);
    SosSem *s = sos_sem_from_ptr_locked((uintptr_t)sem);
    if (!s) s = sos_sem_from_ptr_locked((uintptr_t)*sem);
    if (!s) {
        /* Inline PS4/FreeBSD sem_t (e.g. _magic == 0xffff736d) initialized without our sem_init */
        const uintptr_t key = (uintptr_t)sem;
        for (int i = 0; i < SOS_SEM_MAX; ++i) {
            if (sos_sem_pool[i].used && sos_sem_pool[i].guest_addr == key) {
                s = &sos_sem_pool[i];
                break;
            }
        }
        if (!s) {
            const uint32_t magic = *(const uint32_t *)sem;
            if ((magic & 0xffffu) == 0x736du || magic == 0) {
                for (int k = 0; k < SOS_SEM_MAX; ++k) {
                    int idx = (sos_sem_cursor + k) % SOS_SEM_MAX;
                    SosSem *cand = &sos_sem_pool[idx];
                    if (!cand->used && __atomic_load_n(&cand->refs, __ATOMIC_ACQUIRE) == 0) {
                        s = cand;
                        sos_sem_cursor = (idx + 1) % SOS_SEM_MAX;
                        if (!s->inited) {
                            pthread_mutex_init(&s->lock, NULL);
                            pthread_cond_init(&s->cond, NULL);
                            s->inited = 1;
                        }
                        /* FreeBSD struct _sem { uint32_t _magic; uint32_t _has_waiters; uint32_t _count; } */
                        uint32_t cnt = ((const uint32_t *)sem)[2];
                        if (cnt > 100000u) cnt = 0;
                        pthread_mutex_lock(&s->lock);
                        s->value = (int32_t)cnt;
                        s->max_value = 0x7fffffff;
                        pthread_mutex_unlock(&s->lock);
                        s->guest_addr = key;
                        s->used = 1;
                        break;
                    }
                }
            }
        }
    }
    if (s) __atomic_fetch_add(&s->refs, 1, __ATOMIC_ACQ_REL);
    pthread_mutex_unlock(&sos_sem_pool_lock);
    return s;
}

static void sos_sem_release(SosSem *s)
{
    if (s) __atomic_fetch_sub(&s->refs, 1, __ATOMIC_RELEASE);
}

static int sos_posix_sem_init(SosSem **out_sem, int pshared, uint32_t value)
{
    (void)pshared;
    if (!out_sem) return -1;
    const uintptr_t key = (uintptr_t)out_sem;
    pthread_mutex_lock(&sos_sem_pool_lock);
    for (int i = 0; i < SOS_SEM_MAX; ++i) {
        if (sos_sem_pool[i].used && sos_sem_pool[i].guest_addr == key) {
            sos_sem_pool[i].guest_addr = 0;
        }
    }
    SosSem *s = NULL;
    for (int k = 0; k < SOS_SEM_MAX; ++k) {
        int idx = (sos_sem_cursor + k) % SOS_SEM_MAX;
        SosSem *cand = &sos_sem_pool[idx];
        if (!cand->used && __atomic_load_n(&cand->refs, __ATOMIC_ACQUIRE) == 0) {
            s = cand;
            sos_sem_cursor = (idx + 1) % SOS_SEM_MAX;
            if (!s->inited) {
                pthread_mutex_init(&s->lock, NULL);
                pthread_cond_init(&s->cond, NULL);
                s->inited = 1;
            }
            pthread_mutex_lock(&s->lock);
            s->value = (int32_t)value;
            s->max_value = 0x7fffffff;
            pthread_mutex_unlock(&s->lock);
            s->guest_addr = key;
            s->used = 1;
            break;
        }
    }
    pthread_mutex_unlock(&sos_sem_pool_lock);
    if (!s) {
        fprintf(stderr, "SEM init FAILED: pool full (%d)\n", SOS_SEM_MAX);
        return -1;
    }
    *out_sem = s;
    return 0;
}

static int sos_posix_sem_destroy(SosSem **sem)
{
    if (!sem) return -1;
    pthread_mutex_lock(&sos_sem_pool_lock);
    int is_indirect = 0;
    SosSem *s = sos_sem_from_ptr_locked((uintptr_t)sem);
    if (!s) {
        s = sos_sem_from_ptr_locked((uintptr_t)*sem);
        if (s) is_indirect = 1;
    }
    if (!s) {
        const uintptr_t key = (uintptr_t)sem;
        for (int i = 0; i < SOS_SEM_MAX; ++i) {
            if (sos_sem_pool[i].used && sos_sem_pool[i].guest_addr == key) {
                s = &sos_sem_pool[i];
                break;
            }
        }
    }
    if (!s) {
        pthread_mutex_unlock(&sos_sem_pool_lock);
        return -1;
    }
    s->used = 0;
    s->guest_addr = 0;
    if (is_indirect) *sem = NULL;
    pthread_mutex_unlock(&sos_sem_pool_lock);
    return 0;
}

static int sos_posix_sem_wait(SosSem **sem)
{
    SosSem *s = sos_sem_acquire(sem);
    if (!s) return -1;
    pthread_mutex_lock(&s->lock);
    while (s->value <= 0) pthread_cond_wait(&s->cond, &s->lock);
    --s->value;
    pthread_mutex_unlock(&s->lock);
    sos_sem_release(s);
    return 0;
}

static int sos_posix_sem_trywait(SosSem **sem)
{
    SosSem *s = sos_sem_acquire(sem);
    if (!s) return -1;
    pthread_mutex_lock(&s->lock);
    if (s->value > 0) {
        --s->value;
        pthread_mutex_unlock(&s->lock);
        sos_sem_release(s);
        return 0;
    }
    pthread_mutex_unlock(&s->lock);
    sos_sem_release(s);
    errno = EAGAIN;
    return -1;
}

static int sos_posix_sem_timedwait(SosSem **sem, const struct timespec *abstime)
{
    SosSem *s = sos_sem_acquire(sem);
    if (!s) return -1;
    struct timespec norm = {0};
    if (abstime) {
        norm = *abstime;
        if (norm.tv_nsec >= 1000000000L) {
            norm.tv_sec += norm.tv_nsec / 1000000000L;
            norm.tv_nsec %= 1000000000L;
        } else if (norm.tv_nsec < 0) {
            norm.tv_nsec = 0;
        }
    }
    pthread_mutex_lock(&s->lock);
    int rc = 0;
    while (s->value <= 0) {
        if (abstime) {
            int w = pthread_cond_timedwait(&s->cond, &s->lock, &norm);
            if (w != 0) { errno = (w == ETIMEDOUT) ? ETIMEDOUT : w; rc = -1; break; }
        } else {
            pthread_cond_wait(&s->cond, &s->lock);
        }
    }
    if (rc == 0) --s->value;
    pthread_mutex_unlock(&s->lock);
    sos_sem_release(s);
    return rc;
}

static int sos_posix_sem_reltimedwait(SosSem **sem, uint32_t usec)
{
    struct timespec deadline;
    clock_gettime(CLOCK_REALTIME, &deadline);
    uint64_t ns = (uint64_t)deadline.tv_nsec + (uint64_t)usec * 1000ULL;
    deadline.tv_sec += (time_t)(ns / 1000000000ULL);
    deadline.tv_nsec = (long)(ns % 1000000000ULL);
    return sos_posix_sem_timedwait(sem, &deadline);
}

static int sos_posix_sem_post(SosSem **sem)
{
    SosSem *s = sos_sem_acquire(sem);
    if (!s) return -1;
    pthread_mutex_lock(&s->lock);
    ++s->value;
    pthread_cond_signal(&s->cond);
    pthread_mutex_unlock(&s->lock);
    sos_sem_release(s);
    return 0;
}

static int sos_posix_sem_getvalue(SosSem **sem, int32_t *sval)
{
    SosSem *s = sos_sem_acquire(sem);
    if (!s) return -1;
    pthread_mutex_lock(&s->lock);
    if (sval) *sval = s->value;
    pthread_mutex_unlock(&s->lock);
    sos_sem_release(s);
    return 0;
}

static int sos_sce_pthread_sem_init(SosSem **sem, int32_t flag, int32_t init_count,
                                    int32_t max_count, const char *name)
{
    (void)flag; (void)name;
    if (!sem || init_count < 0)
        return (int)0x80020016u;
    if (sos_posix_sem_init(sem, 0, (uint32_t)init_count) != 0)
        return (int)0x8002000cu;
    if (max_count > 0 && *sem) (*sem)->max_value = max_count;
    return 0;
}

static int sos_sce_pthread_sem_destroy(SosSem **sem)
{
    return sos_posix_sem_destroy(sem) == 0 ? 0 : (int)0x80020016u;
}

static int sos_sce_pthread_sem_wait(SosSem **sem)
{
    return sos_posix_sem_wait(sem) == 0 ? 0 : (int)0x80020016u;
}

static int sos_sce_pthread_sem_trywait(SosSem **sem)
{
    return sos_posix_sem_trywait(sem) == 0 ? 0 : (int)0x80020023u; // EAGAIN
}

static int sos_sce_pthread_sem_timedwait(SosSem **sem, uint32_t usec)
{
    return sos_posix_sem_reltimedwait(sem, usec) == 0 ? 0 : (int)0x8002003cu; // ETIMEDOUT
}

static int sos_sce_pthread_sem_post(SosSem **sem)
{
    return sos_posix_sem_post(sem) == 0 ? 0 : (int)0x80020016u;
}

static int sos_sce_pthread_sem_getvalue(SosSem **sem, int32_t *sval)
{
    return sos_posix_sem_getvalue(sem, sval) == 0 ? 0 : (int)0x80020016u;
}

static int sos_pthread_equal(uintptr_t a, uintptr_t b) { return a == b; }
static int sos_pthread_getschedparam(uintptr_t tid, int *policy, int *param)
{
    (void)tid;
    if (policy) *policy = 0;
    if (param) *param = 700;
    return 0;
}
static int sos_sched_prio_max(int policy) { (void)policy; return 767; }
static int sos_sched_prio_min(int policy) { (void)policy; return 256; }
static int sos_mouse_open(void) { return 1; }
static int sos_getrusage(int who, void *usage)
{
    (void)who;
    if (usage) memset(usage, 0, 144);
    return 0;
}

/* ---- Dynamic module loading (sceKernelLoadStartModule / sceKernelDlsym) ---- */

#define SOS_MAX_LINKED_MODULES 32
typedef struct {
    char name[64];
    uintptr_t init_addr;
    int started;
} SosLinkedModule;

typedef struct {
    uint32_t module_index;
    char nid[12];
    uint64_t address;
} SosLinkedExport;

static uintptr_t sos_linked_image_base = 0;
static SosLinkedModule sos_linked_modules[SOS_MAX_LINKED_MODULES];
static size_t sos_linked_module_count = 0;
static SosLinkedExport *sos_linked_exports = NULL;
static size_t sos_linked_export_count = 0;
static size_t sos_linked_export_cap = 0;

typedef struct {
    char name[64];
    uintptr_t seg0_addr;
    size_t seg0_size;
    uintptr_t eh_frame_hdr_addr;
    size_t eh_frame_hdr_size;
    uintptr_t eh_frame_addr;
    size_t eh_frame_size;
} SosUnwindModule;

static SosUnwindModule sos_unwind_modules[SOS_MAX_LINKED_MODULES + 1];
static size_t sos_unwind_module_count = 0;

void bb_switch_hle_register_unwind_module(BbSwitchHle *hle, const char *name,
                                          uintptr_t seg0_addr, size_t seg0_size,
                                          uintptr_t eh_frame_hdr_addr, size_t eh_frame_hdr_size)
{
    (void)hle;
    if (!name || !seg0_addr || !seg0_size || sos_unwind_module_count >= SOS_MAX_LINKED_MODULES + 1)
        return;
    SosUnwindModule *u = &sos_unwind_modules[sos_unwind_module_count++];
    memset(u, 0, sizeof(*u));
    snprintf(u->name, sizeof(u->name), "%s", name);
    u->seg0_addr = seg0_addr;
    u->seg0_size = seg0_size;
    u->eh_frame_hdr_addr = eh_frame_hdr_addr;
    u->eh_frame_hdr_size = eh_frame_hdr_size;
    if (eh_frame_hdr_addr && eh_frame_hdr_size >= 8) {
        const uint8_t *hdr = (const uint8_t *)eh_frame_hdr_addr;
        if (hdr[0] == 1 && hdr[1] == 0x1b) {
            int32_t rel = 0;
            memcpy(&rel, hdr + 4, 4);
            uintptr_t eh_addr = (uintptr_t)((intptr_t)(eh_frame_hdr_addr + 4) + (intptr_t)rel);
            u->eh_frame_addr = eh_addr;
            if (eh_addr < eh_frame_hdr_addr)
                u->eh_frame_size = eh_frame_hdr_addr - eh_addr;
            else if (seg0_addr + seg0_size > eh_addr)
                u->eh_frame_size = (seg0_addr + seg0_size) - eh_addr;
        }
    }
}

typedef struct {
    uint64_t st_size;
    char name[256];
    uint64_t eh_frame_hdr_addr;
    uint64_t eh_frame_addr;
    uint64_t eh_frame_size;
    uint64_t seg0_addr;
    uint64_t seg0_size;
} SosModuleInfoForUnwind;

static int32_t sos_get_module_info_for_unwind(uintptr_t addr, int32_t flags,
                                              SosModuleInfoForUnwind *info)
{
    (void)flags;
    if (!info) return (int32_t)0x8002000e; // EFAULT
    for (size_t i = 0; i < sos_unwind_module_count; ++i) {
        const SosUnwindModule *u = &sos_unwind_modules[i];
        if (addr >= u->seg0_addr && addr < u->seg0_addr + u->seg0_size) {
            uint64_t st_size = info->st_size;
            memset(info, 0, sizeof(*info));
            info->st_size = st_size ? st_size : sizeof(*info);
            snprintf(info->name, sizeof(info->name), "%s", u->name);
            info->eh_frame_hdr_addr = (uint64_t)u->eh_frame_hdr_addr;
            info->eh_frame_addr = (uint64_t)u->eh_frame_addr;
            info->eh_frame_size = (uint64_t)u->eh_frame_size;
            info->seg0_addr = (uint64_t)u->seg0_addr;
            info->seg0_size = (uint64_t)u->seg0_size;
            return 0;
        }
    }
    return (int32_t)0x80020002; // ENOENT
}

void bb_switch_hle_register_linked_module(BbSwitchHle *hle, uintptr_t image_base,
                                          const char *name, uint64_t init_offset,
                                          int started)
{
    (void)hle;
    if (image_base) sos_linked_image_base = image_base;
    if (!name || sos_linked_module_count >= SOS_MAX_LINKED_MODULES) return;
    SosLinkedModule *m = &sos_linked_modules[sos_linked_module_count];
    snprintf(m->name, sizeof(m->name), "%s", name);
    m->init_addr = (image_base && init_offset) ? (image_base + (uintptr_t)init_offset) : 0;
    m->started = started;
    sos_linked_module_count++;
}

void bb_switch_hle_add_linked_export(BbSwitchHle *hle, uint32_t module_index,
                                     const char nid[12], uint64_t address)
{
    (void)hle;
    if (!nid) return;
    if (sos_linked_export_count == sos_linked_export_cap) {
        size_t next = sos_linked_export_cap ? sos_linked_export_cap * 2 : 1024;
        SosLinkedExport *grown = (SosLinkedExport *)realloc(
            sos_linked_exports, next * sizeof(*grown));
        if (!grown) return;
        sos_linked_exports = grown;
        sos_linked_export_cap = next;
    }
    SosLinkedExport *e = &sos_linked_exports[sos_linked_export_count++];
    e->module_index = module_index;
    memcpy(e->nid, nid, 11);
    e->nid[11] = '\0';
    e->address = address;
}

static uint32_t sos_rol32(uint32_t v, unsigned n)
{
    return (v << n) | (v >> (32u - n));
}

static void sos_sha1(const uint8_t *msg, size_t len, uint8_t out[20])
{
    uint32_t h0 = 0x67452301u, h1 = 0xEFCDAB89u, h2 = 0x98BADCFEu;
    uint32_t h3 = 0x10325476u, h4 = 0xC3D2E1F0u;
    const size_t total = ((len + 9u + 63u) / 64u) * 64u;
    uint8_t buf[1024];
    if (total > sizeof(buf)) { memset(out, 0, 20); return; }
    memset(buf, 0, total);
    memcpy(buf, msg, len);
    buf[len] = 0x80;
    const uint64_t bits = (uint64_t)len * 8u;
    for (int i = 0; i < 8; ++i)
        buf[total - 1 - i] = (uint8_t)(bits >> (8 * i));
    for (size_t off = 0; off < total; off += 64) {
        uint32_t w[80];
        for (int i = 0; i < 16; ++i) {
            const uint8_t *p = buf + off + i * 4;
            w[i] = ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
                   ((uint32_t)p[2] << 8) | (uint32_t)p[3];
        }
        for (int i = 16; i < 80; ++i)
            w[i] = sos_rol32(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
        uint32_t a = h0, b = h1, c = h2, d = h3, e = h4;
        for (int i = 0; i < 80; ++i) {
            uint32_t f, k;
            if (i < 20)      { f = (b & c) | ((~b) & d); k = 0x5A827999u; }
            else if (i < 40) { f = b ^ c ^ d;            k = 0x6ED9EBA1u; }
            else if (i < 60) { f = (b & c) | (b & d) | (c & d); k = 0x8F1BBCDCu; }
            else             { f = b ^ c ^ d;            k = 0xCA62C1D6u; }
            const uint32_t t = sos_rol32(a, 5) + f + e + k + w[i];
            e = d; d = c; c = sos_rol32(b, 30); b = a; a = t;
        }
        h0 += a; h1 += b; h2 += c; h3 += d; h4 += e;
    }
    const uint32_t hs[5] = { h0, h1, h2, h3, h4 };
    for (int i = 0; i < 5; ++i) {
        out[i * 4 + 0] = (uint8_t)(hs[i] >> 24);
        out[i * 4 + 1] = (uint8_t)(hs[i] >> 16);
        out[i * 4 + 2] = (uint8_t)(hs[i] >> 8);
        out[i * 4 + 3] = (uint8_t)(hs[i]);
    }
}

static void sos_compute_ps4_nid(const char *symbol, char out[12])
{
    static const uint8_t salt[16] = {
        0x51, 0x8d, 0x64, 0xa6, 0x35, 0xde, 0xd8, 0xc1,
        0xe6, 0xb0, 0x39, 0xb1, 0xc3, 0xe5, 0x52, 0x30
    };
    static const char alpha[65] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+-";
    uint8_t input[544];
    size_t slen = strlen(symbol);
    if (slen > sizeof(input) - sizeof(salt)) slen = sizeof(input) - sizeof(salt);
    memcpy(input, symbol, slen);
    memcpy(input + slen, salt, sizeof(salt));
    uint8_t digest[20];
    sos_sha1(input, slen + sizeof(salt), digest);
    uint64_t val = 0;
    for (int i = 7; i >= 0; --i)
        val = (val << 8) | (uint64_t)digest[i];
    for (int i = 0; i < 10; ++i)
        out[i] = alpha[(val >> (58 - 6 * i)) & 63u];
    out[10] = alpha[(val & 15u) << 2];
    out[11] = '\0';
}

static int sos_strieq(const char *a, const char *b)
{
    while (*a && *b) {
        unsigned char ca = (unsigned char)*a++;
        unsigned char cb = (unsigned char)*b++;
        if (ca >= 'A' && ca <= 'Z') ca += 32;
        if (cb >= 'A' && cb <= 'Z') cb += 32;
        if (ca != cb) return 0;
    }
    return *a == '\0' && *b == '\0';
}

static int sos_kernel_load_start_module(const char *path, size_t args,
                                        const void *argp, uint32_t flags,
                                        const void *opt, int *res)
{
    (void)opt;
    if (res) *res = 0;
    static unsigned hit_log = 0, miss_log = 0;
    if (!path) {
        if (++miss_log <= 32)
            fprintf(stderr, "DYNLIB: sceKernelLoadStartModule(NULL) -> EINVAL\n");
        return (int)0x80020016u;
    }
    const char *base = strrchr(path, '/');
    const char *bslash = strrchr(path, '\\');
    if (bslash && (!base || bslash > base)) base = bslash;
    base = base ? base + 1 : path;
    for (size_t i = 0; i < sos_linked_module_count; ++i) {
        if (sos_strieq(base, sos_linked_modules[i].name)) {
            if (!sos_linked_modules[i].started && sos_linked_modules[i].init_addr &&
                active && active->guest_call) {
                sos_linked_modules[i].started = 1;
                static const uint32_t fallback_argp[4] = {0x10u, 0x200u, 0u, 0u};
                const uint64_t call_args[3] = {
                    argp ? (uint64_t)args : 16u,
                    argp ? (uint64_t)(uintptr_t)argp : (uint64_t)(uintptr_t)fallback_argp,
                    0u,
                };
                fprintf(stderr,
                        "DYNLIB: deferred start %s(args=%zu, argp=%p) at %#lx\n",
                        sos_linked_modules[i].name, args, argp,
                        (unsigned long)sos_linked_modules[i].init_addr);
                const int rc = (int)active->guest_call(sos_linked_modules[i].init_addr,
                                                       3, call_args, active->opaque);
                fprintf(stderr, "DYNLIB: deferred start %s -> %d\n",
                        sos_linked_modules[i].name, rc);
                if (res) *res = rc;
            }
            (void)hit_log;
            return (int)(i + 1);
        }
    }
    if (++miss_log <= 16)
        fprintf(stderr, "DYNLIB: LoadStart(\"%s\") -> ENOENT\n", path);
    return (int)0x80020002u; /* SCE_KERNEL_ERROR_ENOENT */
}

static int sos_kernel_dlsym(int handle, const char *symbol, void **addrp)
{
    static unsigned miss_log = 0;
    if (!symbol || !addrp || handle <= 0 || (size_t)handle > sos_linked_module_count) {
        if (++miss_log <= 16)
            fprintf(stderr, "DYNLIB: dlsym(h=%d, sym=%s) -> EINVAL\n",
                    handle, symbol ? symbol : "(null)");
        return (int)0x80020016u;
    }
    char nid[12];
    sos_compute_ps4_nid(symbol, nid);
    const uint32_t mod_idx = (uint32_t)(handle - 1);
    const size_t symlen = strlen(symbol);
    for (size_t i = 0; i < sos_linked_export_count; ++i) {
        if (sos_linked_exports[i].module_index != mod_idx) continue;
        if (memcmp(sos_linked_exports[i].nid, nid, 11) == 0 ||
            (symlen == 11 && memcmp(sos_linked_exports[i].nid, symbol, 11) == 0)) {
            void *addr = (void *)(sos_linked_image_base + sos_linked_exports[i].address);
            *addrp = addr;
            return 0;
        }
    }
    *addrp = NULL;
    return (int)0x80020003u; /* SCE_KERNEL_ERROR_ESRCH */
}

static int sos_kernel_stop_unload_module(int handle, size_t args,
                                         const void *argp, uint32_t flags,
                                         const void *opt, int *res)
{
    (void)args; (void)argp; (void)flags; (void)opt;
    if (res) *res = 0;
    static unsigned unload_log = 0;
    if (++unload_log <= 16)
        fprintf(stderr, "DYNLIB: sceKernelStopUnloadModule(h=%d) -> 0\n", handle);
    return 0;
}

// FreeBSD / PS4 _umtx_op(obj, op, val, uaddr, uaddr2) backed by Horizon address arbiter.
typedef struct {
    struct timespec _timeout;
    uint32_t _flags;
    uint32_t _clockid;
} SosUmtxTime;

static int64_t sos_umtx_timeout_ns(void *uaddr, void *uaddr2)
{
    if (!uaddr2) return -1;
    struct timespec ts;
    int is_abs = 0;
    uint32_t clockid = 0;
    if ((uintptr_t)uaddr == sizeof(SosUmtxTime)) {
        const SosUmtxTime *ut = (const SosUmtxTime *)uaddr2;
        ts = ut->_timeout;
        is_abs = (ut->_flags & 1u) != 0; // UMTX_ABSTIME
        clockid = ut->_clockid;
    } else {
        ts = *(const struct timespec *)uaddr2;
    }
    if (is_abs) {
        struct timespec now;
        clock_gettime((clockid == 4 || clockid == 1) ? CLOCK_MONOTONIC : CLOCK_REALTIME, &now);
        int64_t sec = (int64_t)ts.tv_sec - (int64_t)now.tv_sec;
        int64_t nsec = (int64_t)ts.tv_nsec - (int64_t)now.tv_nsec;
        if (sec > 3600) sec = 3600;
        if (sec < -1) return 0;
        int64_t diff = sec * 1000000000LL + nsec;
        return diff > 0 ? diff : 0;
    }
    if (ts.tv_sec < 0 || (ts.tv_sec == 0 && ts.tv_nsec <= 0)) return 0;
    int64_t sec = ts.tv_sec > 3600 ? 3600 : (int64_t)ts.tv_sec;
    int64_t nsec = ts.tv_nsec < 0 ? 0 : (ts.tv_nsec > 999999999L ? 999999999L : (int64_t)ts.tv_nsec);
    return sec * 1000000000LL + nsec;
}

static int32_t sos_umtx_op(void *obj, int32_t op, uint64_t val, void *uaddr, void *uaddr2)
{
    if (!obj) { errno = EFAULT; return -1; }
    switch (op) {
    case 2:  // UMTX_OP_WAIT (64-bit)
    case 11: // UMTX_OP_WAIT_UINT
    case 15: // UMTX_OP_WAIT_UINT_PRIVATE
    {
        if (op == 2 && __atomic_load_n((uint64_t *)obj, __ATOMIC_ACQUIRE) != val) return 0;
        if (op != 2 && __atomic_load_n((uint32_t *)obj, __ATOMIC_ACQUIRE) != (uint32_t)val) return 0;
        const int64_t timeout_ns = sos_umtx_timeout_ns(uaddr, uaddr2);
        if (timeout_ns == 0) { errno = ETIMEDOUT; return -1; }
#ifdef __SWITCH__
        uint32_t rc = svcWaitForAddress(obj, 2 /* WaitIfEqual */, (int64_t)(int32_t)(uint32_t)val, timeout_ns);
        if (rc == 0xea01u) { errno = ETIMEDOUT; return -1; }
#else
        bb_futex_wait((BbFutexWord *)obj, (uint32_t)val, timeout_ns);
#endif
        return 0;
    }
    case 3:  // UMTX_OP_WAKE
    case 16: // UMTX_OP_WAKE_PRIVATE
    {
        int32_t count = (val == 0 || val >= (uint64_t)INT32_MAX) ? -1 : (int32_t)val;
        bb_futex_wake((BbFutexWord *)obj, count);
        return 0;
    }
    case 19: // UMTX_OP_SEM_WAIT
    case 23: // UMTX_OP_SEM2_WAIT
    {
        uint32_t cur = __atomic_load_n((uint32_t *)obj, __ATOMIC_ACQUIRE);
        if ((cur & 0x7fffffffu) != 0) return 0;
        const int64_t timeout_ns = sos_umtx_timeout_ns(uaddr, uaddr2);
        if (timeout_ns == 0) { errno = ETIMEDOUT; return -1; }
#ifdef __SWITCH__
        uint32_t rc = svcWaitForAddress(obj, 2, (int64_t)(int32_t)cur, timeout_ns);
        if (rc == 0xea01u) { errno = ETIMEDOUT; return -1; }
#else
        bb_futex_wait((BbFutexWord *)obj, cur, timeout_ns);
#endif
        return 0;
    }
    case 20: // UMTX_OP_SEM_WAKE
    case 24: // UMTX_OP_SEM2_WAKE
    {
        bb_futex_wake((BbFutexWord *)obj, 1);
        return 0;
    }
    default:
        return 0;
    }
}

// ---- PS4 SaveDataMemory2 (file-backed persistent memory slots for Unity PlayerPrefs / saves) ----
enum { SOS_SAVEMEM_SLOTS = 8, SOS_SAVEMEM_MAX_BYTES = 16 * 1024 * 1024 };

typedef struct {
    void *buf;
    size_t bufSize;
    int64_t offset;
    uint8_t reserved[40];
} SosSaveMemData;
_Static_assert(sizeof(SosSaveMemData) == 64, "OrbisSaveDataMemoryData");

typedef struct {
    uint32_t option;
    int32_t userId;
    size_t memorySize;
    size_t iconMemorySize;
    const void *initParam;
    const void *initIcon;
    uint32_t slotId;
    uint8_t reserved[20];
} SosSaveMemSetup2;
_Static_assert(sizeof(SosSaveMemSetup2) == 64, "OrbisSaveDataMemorySetup2");

typedef struct {
    size_t existedMemorySize;
    uint8_t reserved[16];
} SosSaveMemSetupResult;
_Static_assert(sizeof(SosSaveMemSetupResult) == 24, "OrbisSaveDataMemorySetupResult");

typedef struct {
    int32_t userId;
    uint32_t pad;
    SosSaveMemData *data;
    void *param;
    void *icon;
    uint32_t slotId;
    uint8_t reserved[28];
} SosSaveMemGet2;
_Static_assert(sizeof(SosSaveMemGet2) == 64, "OrbisSaveDataMemoryGet2");

typedef struct {
    int32_t userId;
    uint32_t pad;
    const SosSaveMemData *data;
    const void *param;
    const void *icon;
    uint32_t dataNum;
    uint32_t slotId;
    uint8_t reserved[32];
} SosSaveMemSet2;
_Static_assert(sizeof(SosSaveMemSet2) == 72, "OrbisSaveDataMemorySet2");

typedef struct {
    int32_t userId;
    uint32_t slotId;
    uint32_t option;
    uint8_t reserved[28];
} SosSaveMemSync;
_Static_assert(sizeof(SosSaveMemSync) == 40, "OrbisSaveDataMemorySync");

typedef struct {
    uint8_t *data;
    size_t size;
    uint8_t param[1032];
    int has_param;
} SosSaveMemSlot;

static SosSaveMemSlot sos_savemem_slots[SOS_SAVEMEM_SLOTS];
static pthread_mutex_t sos_savemem_lock = PTHREAD_MUTEX_INITIALIZER;

static void sos_savemem_path(uint32_t slot, char *out, size_t cap)
{
#ifdef __SWITCH__
    mkdir("/switch/sons-of-sparta-nx2", 0777);
    mkdir("/switch/sons-of-sparta-nx2/save", 0777);
    snprintf(out, cap, "/switch/sons-of-sparta-nx2/save/mem_slot%u.bin", slot);
#else
    snprintf(out, cap, "mem_slot%u.bin", slot);
#endif
}

static void sos_savemem_flush_locked(uint32_t slot)
{
    if (slot >= SOS_SAVEMEM_SLOTS || !sos_savemem_slots[slot].data) return;
    char path[256];
    sos_savemem_path(slot, path, sizeof(path));
    FILE *f = fopen(path, "wb");
    if (f) {
        fwrite(sos_savemem_slots[slot].data, 1, sos_savemem_slots[slot].size, f);
        fclose(f);
    }
}

static int32_t sos_savedata_setup_mem2(const SosSaveMemSetup2 *setup, SosSaveMemSetupResult *result)
{
    if (!setup) return (int32_t)0x809f0004; // SCE_SAVE_DATA_ERROR_PARAMETER
    uint32_t slot = setup->slotId;
    if (slot >= SOS_SAVEMEM_SLOTS) slot = 0;
    if (setup->memorySize > SOS_SAVEMEM_MAX_BYTES) return (int32_t)0x809f0004;

    pthread_mutex_lock(&sos_savemem_lock);
    SosSaveMemSlot *s = &sos_savemem_slots[slot];
    size_t existed = 0;
    if (setup->memorySize == 0) {
        free(s->data);
        s->data = NULL;
        s->size = 0;
    } else {
        uint8_t *buf = (uint8_t *)calloc(1, setup->memorySize);
        if (!buf) {
            pthread_mutex_unlock(&sos_savemem_lock);
            return (int32_t)0x809f0001;
        }
        char path[256];
        sos_savemem_path(slot, path, sizeof(path));
        FILE *f = fopen(path, "rb");
        if (f) {
            fseek(f, 0, SEEK_END);
            long fsz = ftell(f);
            fseek(f, 0, SEEK_SET);
            if (fsz > 0) {
                existed = (size_t)fsz;
                size_t to_read = existed < setup->memorySize ? existed : setup->memorySize;
                if (fread(buf, 1, to_read, f) != to_read) { /* keep partial */ }
            }
            fclose(f);
        }
        free(s->data);
        s->data = buf;
        s->size = setup->memorySize;
        if (setup->initParam) {
            memcpy(s->param, setup->initParam, sizeof(s->param));
            s->has_param = 1;
        }
        if (existed == 0) sos_savemem_flush_locked(slot);
    }
    pthread_mutex_unlock(&sos_savemem_lock);

    if (result) {
        memset(result, 0, sizeof(*result));
        result->existedMemorySize = existed;
        note_write(result, sizeof(*result));
    }
    fprintf(stderr, "HLE: SaveDataMemory2 setup slot=%u size=%zu existed=%zu\n",
            slot, setup->memorySize, existed);
    fflush(stderr);
    return 0;
}

static int32_t sos_savedata_get_mem2(const SosSaveMemGet2 *get)
{
    if (!get) return (int32_t)0x809f0004;
    uint32_t slot = get->slotId;
    if (slot >= SOS_SAVEMEM_SLOTS) slot = 0;
    pthread_mutex_lock(&sos_savemem_lock);
    SosSaveMemSlot *s = &sos_savemem_slots[slot];
    if (!s->data) {
        pthread_mutex_unlock(&sos_savemem_lock);
        return (int32_t)0x809f0008; // NOT_FOUND
    }
    if (get->data && get->data->buf && get->data->bufSize > 0) {
        int64_t off = get->data->offset;
        size_t len = get->data->bufSize;
        if (off < 0) {
            pthread_mutex_unlock(&sos_savemem_lock);
            return (int32_t)0x809f0004;
        }
        memset(get->data->buf, 0, len);
        if ((size_t)off < s->size) {
            size_t avail = s->size - (size_t)off;
            size_t copy = len < avail ? len : avail;
            memcpy(get->data->buf, s->data + off, copy);
        }
        note_write(get->data->buf, len);
    }
    if (get->param && s->has_param) {
        memcpy(get->param, s->param, sizeof(s->param));
        note_write(get->param, sizeof(s->param));
    }
    pthread_mutex_unlock(&sos_savemem_lock);
    return 0;
}

static int32_t sos_savedata_set_mem2(const SosSaveMemSet2 *set)
{
    if (!set) return (int32_t)0x809f0004;
    uint32_t slot = set->slotId;
    if (slot >= SOS_SAVEMEM_SLOTS) slot = 0;
    pthread_mutex_lock(&sos_savemem_lock);
    SosSaveMemSlot *s = &sos_savemem_slots[slot];
    if (!s->data) {
        pthread_mutex_unlock(&sos_savemem_lock);
        return (int32_t)0x809f0008;
    }
    if (set->data && set->dataNum > 0) {
        for (uint32_t i = 0; i < set->dataNum; ++i) {
            const SosSaveMemData *d = &set->data[i];
            if (!d->buf || d->bufSize == 0) continue;
            if (d->offset < 0 || (size_t)d->offset >= s->size) continue;
            size_t avail = s->size - (size_t)d->offset;
            size_t copy = d->bufSize < avail ? d->bufSize : avail;
            memcpy(s->data + d->offset, d->buf, copy);
        }
    }
    if (set->param) {
        memcpy(s->param, set->param, sizeof(s->param));
        s->has_param = 1;
    }
    sos_savemem_flush_locked(slot);
    pthread_mutex_unlock(&sos_savemem_lock);
    return 0;
}

static int32_t sos_savedata_sync_mem(const SosSaveMemSync *sync)
{
    if (!sync) return (int32_t)0x809f0004;
    uint32_t slot = sync->slotId;
    if (slot >= SOS_SAVEMEM_SLOTS) slot = 0;
    pthread_mutex_lock(&sos_savemem_lock);
    sos_savemem_flush_locked(slot);
    pthread_mutex_unlock(&sos_savemem_lock);
    return 0;
}

// ---- AppContent TemporaryData & Addcont stubs ----
static int32_t sos_appcontent_temp_mount2(uint32_t option, char *mount_point)
{
    (void)option;
    if (!mount_point) return (int32_t)0x80d90002;
#ifdef __SWITCH__
    mkdir("/switch/sons-of-sparta-nx2", 0777);
    mkdir("/switch/sons-of-sparta-nx2/temp0", 0777);
#endif
    memset(mount_point, 0, 16);
    memcpy(mount_point, "/temp0", 7);
    note_write(mount_point, 16);
    return 0;
}

static int32_t sos_appcontent_temp_avail_kb(const char *mount_point, uint64_t *avail_kb)
{
    (void)mount_point;
    if (avail_kb) {
        *avail_kb = 1048576ULL; // 1 GiB
        note_write(avail_kb, sizeof(*avail_kb));
    }
    return 0;
}

static int32_t sos_appcontent_addcont_mount(void)
{
    return (int32_t)0x80d9000b; // SCE_APP_CONTENT_ERROR_DRM_NO_ENTITLEMENT
}

// ---- Offline NpWebApi stubs ----
static int32_t sos_npwebapi_return_id(void) { return 1; }
static int32_t sos_npwebapi_offline(void) { return (int32_t)0x80552910; } // SIGNED_IN_USER_NOT_FOUND
static int32_t sos_npwebapi_err(void) { return -1; }

// ---- Optional PS4 Peripheral stubs (Move, Remoteplay, Camera, IME Keyboard, AudioIn/3D, HMD/VR, SocialScreen, WebBrowser) ----
static int sos_move_inited = 0;
static int32_t sos_move_init(void)
{
    if (sos_move_inited) return (int32_t)0x80ee0002; // ORBIS_MOVE_ERROR_ALREADY_INIT
    sos_move_inited = 1;
    return 0;
}
static int32_t sos_move_term(void)
{
    if (!sos_move_inited) return (int32_t)0x80ee0001; // ORBIS_MOVE_ERROR_NOT_INIT
    sos_move_inited = 0;
    return 0;
}
static int32_t sos_move_open(int32_t user_id, int32_t type, int32_t index)
{
    (void)user_id; (void)type; (void)index;
    if (!sos_move_inited) return (int32_t)0x80ee0001; // ORBIS_MOVE_ERROR_NOT_INIT
    static int32_t handle = 0x30b0000;
    handle += 0x100;
    return handle;
}
static int32_t sos_move_no_controller(void)
{
    if (!sos_move_inited) return (int32_t)0x80ee0001;
    return 1; // ORBIS_MOVE_ERROR_NO_CONTROLLER_CONNECTED
}

static int32_t sos_remoteplay_get_conn_status(int32_t user_id, uint32_t *status)
{
    (void)user_id;
    if (status) {
        *status = 0; // NOT_CONNECTED
        note_write(status, sizeof(*status));
    }
    return 0;
}

static int32_t sos_camera_not_attached(void) { return (int32_t)0x802e0006; }
static int32_t sos_ime_kb_get_info(void *info)
{
    if (info) { memset(info, 0, 128); note_write(info, 128); }
    return 0;
}
static int32_t sos_ime_kb_get_res_id(int32_t user_id, void *arr)
{
    (void)user_id;
    if (arr) { memset(arr, 0, 24); note_write(arr, 24); }
    return 0;
}
static int32_t sos_audioin_open_err(void) { return (int32_t)0x80260103; } // PORT_FULL / unavailable
static int32_t sos_audioin_silent(void) { return 1; }
static int32_t sos_hmd_no_device(void) { return (int32_t)0x80c60004; } // NOT_FOUND / unavailable
static int32_t sos_dialog_status_none(void) { return 0; } // NONE
static int32_t sos_dialog_status_finished(void) { return 3; } // FINISHED

// Stateful CommonDialog / SaveDataDialog / ErrorDialog / MsgDialog / SigninDialog stubs
// Open -> FINISHED (3), Close/Term -> NONE (0), GetResult -> OK (0) / buttonId OK (1)
static int32_t sos_msgdlg_status = 0;
static int32_t sos_errdlg_status = 0;
static int32_t sos_savedlg_status = 0;
static int32_t sos_signindlg_status = 0;
static int32_t sos_webdlg_status = 0;

static int32_t sos_msgdlg_open(const void *p) { (void)p; fprintf(stderr, "HLE: MsgDialogOpen\n"); fflush(stderr); sos_msgdlg_status = 3; return 0; }
static int32_t sos_msgdlg_close(void) { sos_msgdlg_status = 0; return 0; }
static int32_t sos_msgdlg_status_get(void) { return sos_msgdlg_status; }
static int32_t sos_msgdlg_result(void *out)
{
    if (out) {
        int32_t r[10] = {0, 0, 1, 0}; // mode=0, result=OK, buttonId=OK
        memcpy(out, r, sizeof(r));
        note_write(out, sizeof(r));
    }
    return 0;
}

static int32_t sos_errdlg_open(const void *p) { (void)p; fprintf(stderr, "HLE: ErrorDialogOpen\n"); fflush(stderr); sos_errdlg_status = 3; return 0; }
static int32_t sos_errdlg_term(void) { sos_errdlg_status = 0; return 0; }
static int32_t sos_errdlg_status_get(void) { return sos_errdlg_status; }

static int32_t sos_savedlg_open(const void *p) { (void)p; fprintf(stderr, "HLE: SaveDataDialogOpen\n"); fflush(stderr); sos_savedlg_status = 3; return 0; }
static int32_t sos_savedlg_close(void) { sos_savedlg_status = 0; return 0; }
static int32_t sos_savedlg_status_get(void) { return sos_savedlg_status; }
static int32_t sos_savedlg_result(void *out)
{
    if (out) {
        memset(out, 0, 64);
        note_write(out, 64);
    }
    return 0;
}
static int32_t sos_savedlg_ready(void) { return 0; }

static int32_t sos_signindlg_open(const void *p) { (void)p; fprintf(stderr, "HLE: SigninDialogOpen\n"); fflush(stderr); sos_signindlg_status = 3; return 0; }
static int32_t sos_signindlg_term(void) { sos_signindlg_status = 0; return 0; }
static int32_t sos_signindlg_status_get(void) { return sos_signindlg_status; }
static int32_t sos_signindlg_result(void *out)
{
    if (out) {
        int32_t r[4] = {1, 0, 0, 0}; // USER_CANCELED (1) offline
        memcpy(out, r, sizeof(r));
        note_write(out, sizeof(r));
    }
    return 0;
}

static int32_t sos_webdlg_open(const void *p) { (void)p; sos_webdlg_status = 3; return 0; }
static int32_t sos_webdlg_term(void) { sos_webdlg_status = 0; return 0; }
static int32_t sos_webdlg_status_get(void) { return sos_webdlg_status; }
static int32_t sos_webdlg_result(void *out)
{
    if (out) {
        memset(out, 0, 32);
        note_write(out, 32);
    }
    return 0;
}

// Offline NP / NpToolkit2 / NpTrophy helpers
static int32_t sos_np_signed_out(void) { return (int32_t)0x80550006; } // ORBIS_NP_ERROR_SIGNED_OUT
static int32_t sos_np_poll_async(int32_t req_id, int32_t *result)
{
    (void)req_id;
    if (result) {
        *result = (int32_t)0x80550006; // completed: ORBIS_NP_ERROR_SIGNED_OUT
        note_write(result, sizeof(*result));
    }
    return 0; // 0 = done
}
static int32_t sos_np_create_request(void)
{
    static int32_t next_id = 1;
    int32_t id = __atomic_fetch_add(&next_id, 1, __ATOMIC_RELAXED);
    return id > 0 ? id : 1;
}
static int32_t sos_np_parental_info(int32_t req, uint64_t acct, int8_t *age, void *info)
{
    (void)req; (void)acct;
    if (age) { *age = 18; note_write(age, sizeof(*age)); }
    if (info) { memset(info, 0, 4); note_write(info, 4); }
    return 0;
}
static int32_t sos_np_trophy_get_unlock_state(int32_t ctx, int32_t handle, void *flags, uint32_t *count)
{
    (void)ctx; (void)handle;
    if (flags) { memset(flags, 0, 16); note_write(flags, 16); }
    if (count) { *count = 0; note_write(count, sizeof(*count)); }
    return 0;
}
static int32_t sos_audio3d_err(void) { return (int32_t)0x80fe0001; } // Audio3D unavailable -> fallback to AudioOut
static int32_t sos_audio3d_queue_level(int32_t port, uint32_t *level)
{
    (void)port;
    if (level) { *level = 0; note_write(level, sizeof(*level)); }
    return 0;
}

static uintptr_t bb_switch_unity_hle_resolve(const char *name)
{
    if (!name) return 0;
    // libc.prx startup & thread atexit hooks
    if (bb_nid_eq(name, "rNhWz+lvOMU")) return (uintptr_t)sos_set_thread_dtors;
    if (bb_nid_eq(name, "pB-yGZ2nQ9o")) return (uintptr_t)sos_set_thread_atexit_count;
    if (bb_nid_eq(name, "WhCc1w3EhSI")) return (uintptr_t)sos_set_thread_atexit_report;
    if (bb_nid_eq(name, "kbw4UHHSYy0")) return (uintptr_t)sos_pthread_cxa_finalize;
    // pthread keys (TLS)
    if (bb_nid_eq(name, "geDaqgH9lTg")) return (uintptr_t)sos_pthread_key_create;
    if (bb_nid_eq(name, "PrdHuuDekhY")) return (uintptr_t)sos_pthread_key_delete;
    if (bb_nid_eq(name, "+BzXYkqYeLE")) return (uintptr_t)sos_pthread_setspecific;
    if (bb_nid_eq(name, "eoht7mQOCmo")) return (uintptr_t)sos_pthread_getspecific;
    // kernel / Unity queries & memory stubs
    if (bb_nid_eq(name, "WslcK1FQcGI")) return (uintptr_t)sos_kernel_is_neo_mode;
    if (bb_nid_eq(name, "VOx8NGmHXTs")) return (uintptr_t)sos_kernel_get_cpumode;
    if (bb_nid_eq(name, "F9LZ1EbJnfo")) return (uintptr_t)sos_kernel_get_cpumode_game;
    if (bb_nid_eq(name, "WB66evu8bsU")) return (uintptr_t)sos_kernel_get_sdk_version;
    if (bb_nid_eq(name, "97DL5SGOeCQ")) return (uintptr_t)sos_kernel_get_sdk_version;
    if (bb_nid_eq(name, "fUJRLEbJOuQ")) return (uintptr_t)sos_kernel_get_process_name;
    if (bb_nid_eq(name, "JGfTMBOdUJo")) return (uintptr_t)sos_kernel_get_sandbox_word;
    if (bb_nid_eq(name, "VjBtg5Btl94")) return (uintptr_t)sos_kernel_noop_ok;
    if (bb_nid_eq(name, "vSMAm3cxYTY")) return (uintptr_t)sos_kernel_noop_ok; // sceKernelMprotect
    if (bb_nid_eq(name, "3k6kx-zOOSQ")) return (uintptr_t)sos_kernel_noop_ok; // sceKernelMlock
    if (bb_nid_eq(name, "xQIIfJ860sk")) return (uintptr_t)sos_kernel_noop_ok; // sceKernelMunlock
    if (bb_nid_eq(name, "WkwEd3N7w0Y")) return (uintptr_t)sos_kernel_install_exception_handler; // sceKernelInstallExceptionHandler
    if (bb_nid_eq(name, "Qhv5ARAoOEc")) return (uintptr_t)sos_kernel_noop_ok; // sceKernelRemoveExceptionHandler
    if (bb_nid_eq(name, "il03nluKfMk")) return (uintptr_t)sos_kernel_raise_exception; // sceKernelRaiseException
    if (bb_nid_eq(name, "Wl2o5hOVZdw")) return (uintptr_t)sos_kernel_noop_ok; // sceKernelPrintBacktraceWithModuleInfo
    if (bb_nid_eq(name, "yS8U2TGCe1A")) return (uintptr_t)sos_nanosleep;
    if (bb_nid_eq(name, "-ZR+hG7aDHw")) return (uintptr_t)sos_kernel_sleep;
    if (bb_nid_eq(name, "HoLVWNanBBc")) return (uintptr_t)sos_getpid;
    if (bb_nid_eq(name, "VADc3MNQ3cM")) return (uintptr_t)sos_signal_stub;
    if (bb_nid_eq(name, "crb5j7mkk1c")) return (uintptr_t)sos_kernel_noop_ok; // _is_signal_return
    // AddressSanitizer / libc.prx startup hooks (ASan disabled -> NULL/0)
    if (bb_nid_eq(name, "bnZxYgAFeA0")) return (uintptr_t)sos_return_null;    // sceKernelGetSanitizerNewReplaceExternal
    if (bb_nid_eq(name, "py6L8jiVAN8")) return (uintptr_t)sos_return_null;    // sceKernelGetSanitizerMallocReplaceExternal
    if (bb_nid_eq(name, "jh+8XiK4LeE")) return (uintptr_t)sos_kernel_noop_ok; // sceKernelIsAddressSanitizerEnabled
    // Additional pthread / kernel / time stubs
    if (bb_nid_eq(name, "How7B8Oet6k")) return (uintptr_t)sos_pthread_getname; // scePthreadGetname
    if (bb_nid_eq(name, "m5-2bsNfv7s")) return (uintptr_t)sos_kernel_noop_ok;  // scePthreadCondattrInit
    if (bb_nid_eq(name, "waPcxYiR3WA")) return (uintptr_t)sos_kernel_noop_ok;  // scePthreadCondattrDestroy
    if (bb_nid_eq(name, "fgIsQ10xYVA")) return (uintptr_t)sos_kernel_noop_ok;  // sceKernelChmod
    if (bb_nid_eq(name, "0Cq8ipKr9n0")) return (uintptr_t)sos_kernel_noop_ok;  // sceKernelUtimes
    if (bb_nid_eq(name, "0NTHN1NKONI")) return (uintptr_t)sos_convert_local_to_utc; // sceKernelConvertLocaltimeToUtc
    if (bb_nid_eq(name, "-o5uEDpN+oY")) return (uintptr_t)sos_convert_time;         // sceKernelConvertUtcToLocaltime
    if (bb_nid_eq(name, "4fU5yvOkVG4")) return (uintptr_t)sos_get_module_info_for_unwind; // sceSysmoduleGetModuleInfoForUnwind
    if (bb_nid_eq(name, "hHrGoGoNf+s")) return (uintptr_t)sos_kernel_noop_ok;  // sceSysmoduleLoadModuleInternalWithArg
    if (bb_nid_eq(name, "NWtTN10cJzE")) return (uintptr_t)sos_libc_heap_get_trace_info; // sceLibcHeapGetTraceInfo
    if (bb_nid_eq(name, "fJgP+wqifno")) return (uintptr_t)sos_discmap_block_range; // sceDiscMapRequestToBlockRangeWithoutBitmap
    if (bb_nid_eq(name, "-YTW+qXc3CQ")) return (uintptr_t)sos_kernel_noop_ok;  // sceKernelInternalMemoryGetModuleSegmentInfo
    if (bb_nid_eq(name, "RpQJJVKTiFM")) return (uintptr_t)sos_get_module_info_for_unwind; // sceKernelGetModuleInfoForUnwind
    if (bb_nid_eq(name, "f7KBOafysXo")) return (uintptr_t)sos_kernel_noop_ok;  // sceKernelGetModuleInfoFromAddr
    if (bb_nid_eq(name, "OMDRKKAZ8I4")) return (uintptr_t)sos_kernel_noop_ok;  // sceKernelDebugRaiseException
    if (bb_nid_eq(name, "zE-wXIZjLoM")) return (uintptr_t)sos_kernel_noop_ok;  // sceKernelDebugRaiseExceptionOnReleaseMode
    // Time / TSC / UUID / EventFlags / Unity SystemService & UserService
    if (bb_nid_eq(name, "1j3S3n-tTW4")) return (uintptr_t)sos_get_tsc_freq;
    if (bb_nid_eq(name, "BNowx2l588E")) return (uintptr_t)sos_get_process_time_counter_freq;
    if (bb_nid_eq(name, "fgxnMeTNUtY")) return (uintptr_t)sos_get_process_time_counter;
    if (bb_nid_eq(name, "Xjoosiw+XPI")) return (uintptr_t)sos_uuid_create;
    if (bb_nid_eq(name, "EI-5-jlq2dE")) return (uintptr_t)sos_pthread_getthreadid;
    if (bb_nid_eq(name, "wVwPU50pS1c")) return (uintptr_t)sos_kernel_noop_ok;  // sceAudioOutSetMixLevelPadSpk
    if (bb_nid_eq(name, "lUoqwTQu4Go")) return (uintptr_t)sos_user_get_color;
    if (bb_nid_eq(name, "1n37q1Bvc5Y")) return (uintptr_t)sos_system_safe_area;
    if (bb_nid_eq(name, "SsC-m-S9JTA")) return (uintptr_t)sos_system_param_string;
    if (bb_nid_eq(name, "Mr1IgQaRff0")) return (uintptr_t)sos_kernel_noop_ok;  // sceSystemServiceDisablePersonalEyeToEyeDistanceSetting
    if (bb_nid_eq(name, "XbbJC3E+L5M")) return (uintptr_t)sos_kernel_noop_ok;  // sceSystemServicePowerTick
    if (bb_nid_eq(name, "3s8cHiCBKBE")) return (uintptr_t)sos_kernel_noop_ok;  // sceSystemServiceReportAbnormalTermination
    if (bb_nid_eq(name, "BpFoboUJoZU")) return (uintptr_t)sos_ef_create;       // sceKernelCreateEventFlag
    if (bb_nid_eq(name, "8mql9OcQnd4")) return (uintptr_t)sos_ef_delete;       // sceKernelDeleteEventFlag
    if (bb_nid_eq(name, "IOnSvHzqu6A")) return (uintptr_t)sos_ef_set;          // sceKernelSetEventFlag
    if (bb_nid_eq(name, "7uhBFWRAS60")) return (uintptr_t)sos_ef_clear;        // sceKernelClearEventFlag
    if (bb_nid_eq(name, "PZku4ZrXJqg")) return (uintptr_t)sos_ef_cancel;       // sceKernelCancelEventFlag
    if (bb_nid_eq(name, "JTvBflhYazQ")) return (uintptr_t)sos_ef_wait;         // sceKernelWaitEventFlag
    // POSIX & PS4 scePthreadSem semaphores
    if (bb_nid_eq(name, "pDuPEf3m4fI")) return (uintptr_t)sos_posix_sem_init;
    if (bb_nid_eq(name, "cDW233RAwWo")) return (uintptr_t)sos_posix_sem_destroy;
    if (bb_nid_eq(name, "YCV5dGGBcCo")) return (uintptr_t)sos_posix_sem_wait;
    if (bb_nid_eq(name, "WBWzsRifCEA")) return (uintptr_t)sos_posix_sem_trywait;
    if (bb_nid_eq(name, "w5IHyvahg-o")) return (uintptr_t)sos_posix_sem_timedwait;
    if (bb_nid_eq(name, "4SbrhCozqQU")) return (uintptr_t)sos_posix_sem_reltimedwait;
    if (bb_nid_eq(name, "IKP8typ0QUk")) return (uintptr_t)sos_posix_sem_post;
    if (bb_nid_eq(name, "Bq+LRV-N6Hk")) return (uintptr_t)sos_posix_sem_getvalue;
    if (bb_nid_eq(name, "-wUggz2S5yk")) return (uintptr_t)sos_kernel_noop_ok;
    if (bb_nid_eq(name, "GEnUkDZoUwY")) return (uintptr_t)sos_sce_pthread_sem_init;
    if (bb_nid_eq(name, "Vwc+L05e6oE")) return (uintptr_t)sos_sce_pthread_sem_destroy;
    if (bb_nid_eq(name, "C36iRE0F5sE")) return (uintptr_t)sos_sce_pthread_sem_wait;
    if (bb_nid_eq(name, "H2a+IN9TP0E")) return (uintptr_t)sos_sce_pthread_sem_trywait;
    if (bb_nid_eq(name, "fjN6NQHhK8k")) return (uintptr_t)sos_sce_pthread_sem_timedwait;
    if (bb_nid_eq(name, "aishVAiFaYM")) return (uintptr_t)sos_sce_pthread_sem_post;
    if (bb_nid_eq(name, "DjpBvGlaWbQ")) return (uintptr_t)sos_sce_pthread_sem_getvalue;
    // POSIX pthread / sched / fs aliases (libScePosix)
    if (bb_nid_eq(name, "mqULNdimTn0")) return (uintptr_t)sos_pthread_key_create;
    if (bb_nid_eq(name, "6BpEZuDT7YI")) return (uintptr_t)sos_pthread_key_delete;
    if (bb_nid_eq(name, "WrOLvHU0yQM")) return (uintptr_t)sos_pthread_setspecific;
    if (bb_nid_eq(name, "0-KXaS70xy4")) return (uintptr_t)sos_pthread_getspecific;
    if (bb_nid_eq(name, "7Xl257M4VNI")) return (uintptr_t)sos_pthread_equal;
    if (bb_nid_eq(name, "5txKfcMUAok")) return (uintptr_t)sos_kernel_noop_ok; // pthread_mutexattr_setprotocol
    if (bb_nid_eq(name, "FIs3-UQT9sg")) return (uintptr_t)sos_pthread_getschedparam;
    if (bb_nid_eq(name, "P41kTWUS3EI")) return (uintptr_t)sos_pthread_getschedparam; // scePthreadGetschedparam
    if (bb_nid_eq(name, "oIRFTjoILbg")) return (uintptr_t)sos_kernel_noop_ok;        // scePthreadSetschedparam
    // Unity Input / Mouse / Pad / MsgDialog / POSIX startup stubs
    if (bb_nid_eq(name, "Qs0wWulgl7U")) return (uintptr_t)sos_kernel_noop_ok; // sceMouseInit
    if (bb_nid_eq(name, "RaqxZIf6DvE")) return (uintptr_t)sos_mouse_open;     // sceMouseOpen
    if (bb_nid_eq(name, "x8qnXqh-tiM")) return (uintptr_t)sos_kernel_noop_ok; // sceMouseRead
    if (bb_nid_eq(name, "cAnT0Rw-IwU")) return (uintptr_t)sos_kernel_noop_ok; // sceMouseClose
    if (bb_nid_eq(name, "vDLMoJLde8I")) return (uintptr_t)sos_kernel_noop_ok; // scePadSetTiltCorrectionState
    if (bb_nid_eq(name, "r44mAxdSG+U")) return (uintptr_t)sos_kernel_noop_ok; // scePadSetAngularVelocityDeadbandState
    if (bb_nid_eq(name, "rIZnR6eSpvk")) return (uintptr_t)sos_kernel_noop_ok; // scePadResetOrientation
    if (bb_nid_eq(name, "RR4novUEENY")) return (uintptr_t)sos_kernel_noop_ok; // scePadSetLightBar
    if (bb_nid_eq(name, "DscD1i9HX1w")) return (uintptr_t)sos_kernel_noop_ok; // scePadResetLightBar
    if (bb_nid_eq(name, "dhQXEvmrVNQ")) return (uintptr_t)sos_kernel_noop_ok; // scePadSetLightBarBaseBrightness
    if (bb_nid_eq(name, "W2G-yoyMF5U")) return (uintptr_t)sos_kernel_noop_ok; // scePadSetVibrationMode
    if (bb_nid_eq(name, "clVvL4ZDntw")) return (uintptr_t)sos_kernel_noop_ok; // scePadSetMotionSensorState
    if (bb_nid_eq(name, "flYYxek1wy8")) return (uintptr_t)sos_kernel_noop_ok; // scePadSetProcessFocus
    if (bb_nid_eq(name, "DmBx8K+jDWw")) return (uintptr_t)sos_kernel_noop_ok; // scePadSetProcessPrivilege
    if (bb_nid_eq(name, "o-6Y99a8dKU")) return (uintptr_t)sos_kernel_noop_ok; // scePadSetLoginUserNumber
    if (bb_nid_eq(name, "AcslpN1jHR8")) return (uintptr_t)sos_kernel_noop_ok; // scePadDeviceClassGetExtendedInformation
    if (bb_nid_eq(name, "IHPqcbc0zCA")) return (uintptr_t)sos_kernel_noop_ok; // scePadDeviceClassParseData
    if (bb_nid_eq(name, "lDqxaY1UbEo")) return (uintptr_t)sos_kernel_noop_ok;    // sceMsgDialogInitialize
    if (bb_nid_eq(name, "6fIC3XKt2k0")) return (uintptr_t)sos_msgdlg_status_get; // sceMsgDialogUpdateStatus
    if (bb_nid_eq(name, "b06Hh0DPEaE")) return (uintptr_t)sos_msgdlg_open;       // sceMsgDialogOpen
    if (bb_nid_eq(name, "ePw-kqZmelo")) return (uintptr_t)sos_msgdlg_close;      // sceMsgDialogTerminate
    if (bb_nid_eq(name, "HTrcDKlFKuM")) return (uintptr_t)sos_msgdlg_close;      // sceMsgDialogClose
    if (bb_nid_eq(name, "Lr8ovHH9l6A")) return (uintptr_t)sos_msgdlg_result;     // sceMsgDialogGetResult
    if (bb_nid_eq(name, "6H-71OdrpXM")) return (uintptr_t)sos_kernel_noop_ok;    // sceMsgDialogProgressBarSetMsg
    if (bb_nid_eq(name, "wTpfglkmv34")) return (uintptr_t)sos_kernel_noop_ok;    // sceMsgDialogProgressBarSetValue
    if (bb_nid_eq(name, "hHlZQUnlxSM")) return (uintptr_t)sos_getrusage;      // getrusage
    if (bb_nid_eq(name, "c7ZnT7V1B98")) return (uintptr_t)sos_kernel_noop_ok; // rmdir
    if (bb_nid_eq(name, "NN01qLRhiqU")) return (uintptr_t)sos_kernel_noop_ok; // rename
    if (bb_nid_eq(name, "JGMio+21L4c")) return (uintptr_t)sos_kernel_noop_ok; // mkdir
    if (bb_nid_eq(name, "Fjc4-n1+y2g")) return (uintptr_t)sos_kernel_noop_ok; // __elf_phdr_match_addr
    if (bb_nid_eq(name, "Xs9hdiD7sAA")) return (uintptr_t)sos_kernel_noop_ok; // pthread_setschedparam
    if (bb_nid_eq(name, "0D4-FVvEikw")) return (uintptr_t)sos_kernel_noop_ok; // pthread_cancel
    if (bb_nid_eq(name, "lZzFeSxPl08")) return (uintptr_t)sos_kernel_noop_ok; // pthread_setcancelstate
    if (bb_nid_eq(name, "nYBrkGDqxh8")) return (uintptr_t)sos_kernel_noop_ok; // pthread_testcancel
    if (bb_nid_eq(name, "LapIb799SSE")) return (uintptr_t)sos_kernel_noop_ok; // scePthreadTestcancel
    if (bb_nid_eq(name, "B5GmVDKwpn0")) return (uintptr_t)sched_yield;        // pthread_yield
    if (bb_nid_eq(name, "6XG4B33N09g")) return (uintptr_t)sched_yield;        // sched_yield
    if (bb_nid_eq(name, "+U1R4WtXvoc")) return (uintptr_t)sos_kernel_noop_ok; // pthread_detach
    if (bb_nid_eq(name, "CBNtXOoef-E")) return (uintptr_t)sos_sched_prio_max;
    if (bb_nid_eq(name, "m0iS6jNsXds")) return (uintptr_t)sos_sched_prio_min;
    if (bb_nid_eq(name, "z0dtnPxYgtg")) return (uintptr_t)sos_kernel_noop_ok; // chmod
    if (bb_nid_eq(name, "n01yNbQO5W4")) return (uintptr_t)sos_kernel_noop_ok; // fchmod
    if (bb_nid_eq(name, "GDuV00CHrUg")) return (uintptr_t)sos_kernel_noop_ok; // utimes
    if (bb_nid_eq(name, "+0EDo7YzcoU")) return (uintptr_t)sos_kernel_noop_ok; // futimes
    if (bb_nid_eq(name, "juWbTNM+8hw")) return (uintptr_t)sos_kernel_noop_ok; // fsync
    if (bb_nid_eq(name, "8nY19bKoiZk")) return (uintptr_t)sos_kernel_noop_ok; // fcntl
    if (bb_nid_eq(name, "VAzswvTOCzI")) return (uintptr_t)sos_kernel_noop_ok; // unlink
    if (bb_nid_eq(name, "ih4CD9-gghM")) return (uintptr_t)sos_kernel_noop_ok; // ftruncate
    if (bb_nid_eq(name, "14bOACANTBo")) return (uintptr_t)sos_pthread_once;   // scePthreadOnce
    if (bb_nid_eq(name, "mpxAdqW7dKY")) return (uintptr_t)sos_kernel_noop_ok; // libkernel_cpumode_platform
    // Dynamic module loading & futex
    if (bb_nid_eq(name, "04AjkP0jO9U")) return (uintptr_t)sos_umtx_op;                  // _umtx_op
    if (bb_nid_eq(name, "wzvqT4UqKX8")) return (uintptr_t)sos_kernel_load_start_module; // sceKernelLoadStartModule
    if (bb_nid_eq(name, "LwG8g3niqwA")) return (uintptr_t)sos_kernel_dlsym;             // sceKernelDlsym
    if (bb_nid_eq(name, "QKd0qM58Qes")) return (uintptr_t)sos_kernel_stop_unload_module; // sceKernelStopUnloadModule
    // SaveDataMemory2 (Unity PlayerPrefs / save memory slots; sceSaveDataInitialize3 is in bb_switch_savedata.inc)
    if (bb_nid_eq(name, "oQySEUfgXRA")) return (uintptr_t)sos_savedata_setup_mem2;      // sceSaveDataSetupSaveDataMemory2
    if (bb_nid_eq(name, "QwOO7vegnV8")) return (uintptr_t)sos_savedata_get_mem2;        // sceSaveDataGetSaveDataMemory2
    if (bb_nid_eq(name, "cduy9v4YmT4")) return (uintptr_t)sos_savedata_set_mem2;        // sceSaveDataSetSaveDataMemory2
    if (bb_nid_eq(name, "wiT9jeC7xPw")) return (uintptr_t)sos_savedata_sync_mem;        // sceSaveDataSyncSaveDataMemory
    // AppContent TemporaryData, DownloadData & Addcont
    if (bb_nid_eq(name, "buYbeLOGWmA")) return (uintptr_t)sos_appcontent_temp_mount2;   // sceAppContentTemporaryDataMount2
    if (bb_nid_eq(name, "bcolXMmp6qQ")) return (uintptr_t)sos_kernel_noop_ok;           // sceAppContentTemporaryDataUnmount
    if (bb_nid_eq(name, "a5N7lAG0y2Q")) return (uintptr_t)sos_kernel_noop_ok;           // sceAppContentTemporaryDataFormat
    if (bb_nid_eq(name, "SaKib2Ug0yI")) return (uintptr_t)sos_appcontent_temp_avail_kb; // sceAppContentTemporaryDataGetAvailableSpaceKb
    if (bb_nid_eq(name, "Gl6w5i0JokY")) return (uintptr_t)sos_appcontent_temp_avail_kb; // sceAppContentDownloadDataGetAvailableSpaceKb
    if (bb_nid_eq(name, "VANhIWcqYak")) return (uintptr_t)sos_appcontent_addcont_mount; // sceAppContentAddcontMount
    if (bb_nid_eq(name, "3rHWaV-1KC4")) return (uintptr_t)sos_kernel_noop_ok;           // sceAppContentAddcontUnmount
    // Extra libkernel / POSIX helpers
    if (bb_nid_eq(name, "ca7v6Cxulzs")) return (uintptr_t)sos_kernel_noop_ok;           // sceKernelSetGPO
    if (bb_nid_eq(name, "Tz4RNUCBbGI")) return (uintptr_t)sos_kernel_noop_ok;           // _sceKernelRtldThreadAtexitIncrement
    if (bb_nid_eq(name, "8OnWXlgQlvo")) return (uintptr_t)sos_kernel_noop_ok;           // _sceKernelRtldThreadAtexitDecrement
    if (bb_nid_eq(name, "NhpspxdjEKU")) return (uintptr_t)sos_nanosleep;                // _nanosleep
    // Additional SystemService helpers
    if (bb_nid_eq(name, "x1UB9bwDSOw")) return (uintptr_t)sos_kernel_noop_ok;           // sceSystemServiceDisableMusicPlayer
    if (bb_nid_eq(name, "9kPCz7Or+1Y")) return (uintptr_t)sos_kernel_noop_ok;           // sceSystemServiceReenableMusicPlayer
    if (bb_nid_eq(name, "O3irWUQ2s-g")) return (uintptr_t)sos_kernel_noop_ok;           // sceSystemServiceEnablePersonalEyeToEyeDistanceSetting
    if (bb_nid_eq(name, "PQ+SjXAg3EM")) return (uintptr_t)sos_kernel_noop_ok;           // sceSystemServiceDisableSuspendConfirmationDialog
    if (bb_nid_eq(name, "Rn32O5PDlmo")) return (uintptr_t)sos_kernel_noop_ok;           // sceSystemServiceEnableSuspendConfirmationDialog
    if (bb_nid_eq(name, "mPpPxv5CZt4")) return (uintptr_t)sos_kernel_noop_ok;           // sceSystemServiceGetHdrToneMapLuminance
    if (bb_nid_eq(name, "JoBqSQt1yyA")) return (uintptr_t)sos_kernel_noop_ok;           // sceSystemServiceLoadExec
    if (bb_nid_eq(name, "w9wlKcHrmm8")) return (uintptr_t)sos_kernel_noop_ok;           // sceSystemServiceShowControllerSettings
    // Offline NpWebApi
    if (bb_nid_eq(name, "G3AnLNdRBjE")) return (uintptr_t)sos_npwebapi_return_id;       // sceNpWebApiInitialize
    if (bb_nid_eq(name, "zk6c65xoyO0")) return (uintptr_t)sos_npwebapi_return_id;       // sceNpWebApiCreateContextA
    if (bb_nid_eq(name, "XUjdsSTTZ3U")) return (uintptr_t)sos_kernel_noop_ok;           // sceNpWebApiDeleteContext
    if (bb_nid_eq(name, "rdgs5Z1MyFw")) return (uintptr_t)sos_npwebapi_return_id;       // sceNpWebApiCreateRequest
    if (bb_nid_eq(name, "noQgleu+KLE")) return (uintptr_t)sos_kernel_noop_ok;           // sceNpWebApiDeleteRequest
    if (bb_nid_eq(name, "KjNeZ-29ysQ")) return (uintptr_t)sos_npwebapi_offline;         // sceNpWebApiSendRequest2
    if (bb_nid_eq(name, "CQtPRSF6Ds8")) return (uintptr_t)sos_kernel_noop_ok;           // sceNpWebApiReadData
    if (bb_nid_eq(name, "VwJ5L0Higg0")) return (uintptr_t)sos_npwebapi_err;             // sceNpWebApiGetHttpResponseHeaderValue
    if (bb_nid_eq(name, "743ZzEBzlV8")) return (uintptr_t)sos_npwebapi_err;             // sceNpWebApiGetHttpResponseHeaderValueLength
    // libSceMove (no PS Move connected)
    if (bb_nid_eq(name, "j1ITE-EoJmE")) return (uintptr_t)sos_move_init;                // sceMoveInit
    if (bb_nid_eq(name, "tsZi60H4ypY")) return (uintptr_t)sos_move_term;                // sceMoveTerm
    if (bb_nid_eq(name, "HzC60MfjJxU")) return (uintptr_t)sos_move_open;                // sceMoveOpen
    if (bb_nid_eq(name, "GWXTyxs4QbE")) return (uintptr_t)sos_move_no_controller;       // sceMoveGetDeviceInfo
    if (bb_nid_eq(name, "f2bcpK6kJfg")) return (uintptr_t)sos_move_no_controller;       // sceMoveReadStateRecent
    if (bb_nid_eq(name, "T8KYHPs1JE8")) return (uintptr_t)sos_move_no_controller;       // sceMoveSetLightSphere
    if (bb_nid_eq(name, "IFQwtT2CeY0")) return (uintptr_t)sos_move_no_controller;       // sceMoveSetVibration
    // libSceRemoteplay
    if (bb_nid_eq(name, "k1SwgkMSOM8")) return (uintptr_t)sos_kernel_noop_ok;           // sceRemoteplayInitialize
    if (bb_nid_eq(name, "g3PNjYKWqnQ")) return (uintptr_t)sos_remoteplay_get_conn_status; // sceRemoteplayGetConnectionStatus
    if (bb_nid_eq(name, "xQeIryTX7dY")) return (uintptr_t)sos_kernel_noop_ok;           // sceRemoteplayApprove
    if (bb_nid_eq(name, "mrNh78tBpmg")) return (uintptr_t)sos_kernel_noop_ok;           // sceRemoteplayProhibit
    if (bb_nid_eq(name, "7QLrixwVHcU")) return (uintptr_t)sos_kernel_noop_ok;           // sceRemoteplayProhibitStreaming
    // libSceCamera (not attached)
    if (bb_nid_eq(name, "p6n3Npi3YY4")) return (uintptr_t)sos_kernel_noop_ok;           // sceCameraIsAttached -> 0
    if (bb_nid_eq(name, "BHn83xrF92E")) return (uintptr_t)sos_camera_not_attached;      // sceCameraOpen
    if (bb_nid_eq(name, "OMS9LlcrvBo")) return (uintptr_t)sos_kernel_noop_ok;           // sceCameraClose
    if (bb_nid_eq(name, "mxgMmR+1Kr0")) return (uintptr_t)sos_camera_not_attached;      // sceCameraGetFrameData
    if (bb_nid_eq(name, "U3BVwQl2R5Q")) return (uintptr_t)sos_kernel_noop_ok;           // sceCameraIsValidFrameData -> 0
    if (bb_nid_eq(name, "VQ+5kAqsE2Q")) return (uintptr_t)sos_camera_not_attached;      // sceCameraSetConfig
    if (bb_nid_eq(name, "wpeyFwJ+UEI")) return (uintptr_t)sos_camera_not_attached;      // sceCameraSetVideoSync
    if (bb_nid_eq(name, "9EpRYMy7rHU")) return (uintptr_t)sos_camera_not_attached;      // sceCameraStart
    // libSceIme (physical keyboard stubs)
    if (bb_nid_eq(name, "eaFXjfJv3xs")) return (uintptr_t)sos_kernel_noop_ok;           // sceImeKeyboardOpen
    if (bb_nid_eq(name, "PMVehSlfZ94")) return (uintptr_t)sos_kernel_noop_ok;           // sceImeKeyboardClose
    if (bb_nid_eq(name, "VkqLPArfFdc")) return (uintptr_t)sos_ime_kb_get_info;          // sceImeKeyboardGetInfo
    if (bb_nid_eq(name, "dKadqZFgKKQ")) return (uintptr_t)sos_ime_kb_get_res_id;        // sceImeKeyboardGetResourceId
    if (bb_nid_eq(name, "-4GCfYdNF1s")) return (uintptr_t)sos_kernel_noop_ok;           // sceImeUpdate
    // libSceAudioIn & libSceAudio3d
    if (bb_nid_eq(name, "5NE8Sjc7VC8")) return (uintptr_t)sos_audioin_open_err;         // sceAudioInOpen
    if (bb_nid_eq(name, "Jh6WbHhnI68")) return (uintptr_t)sos_kernel_noop_ok;           // sceAudioInClose
    if (bb_nid_eq(name, "LozEOU8+anM")) return (uintptr_t)sos_audioin_open_err;         // sceAudioInInput
    if (bb_nid_eq(name, "BohEAQ7DlUE")) return (uintptr_t)sos_audioin_silent;           // sceAudioInGetSilentState
    if (bb_nid_eq(name, "UmCvjSmuZIw")) return (uintptr_t)sos_kernel_noop_ok;           // sceAudio3dInitialize
    if (bb_nid_eq(name, "WW1TS2iz5yc")) return (uintptr_t)sos_kernel_noop_ok;           // sceAudio3dTerminate
    if (bb_nid_eq(name, "XeDDK0xJWQA")) return (uintptr_t)sos_kernel_noop_ok;           // sceAudio3dPortOpen
    if (bb_nid_eq(name, "OyVqOeVNtSk")) return (uintptr_t)sos_kernel_noop_ok;           // sceAudio3dPortClose
    if (bb_nid_eq(name, "ZOGrxWLgQzE")) return (uintptr_t)sos_kernel_noop_ok;           // sceAudio3dPortFlush
    if (bb_nid_eq(name, "jO2tec4dJ2M")) return (uintptr_t)sos_kernel_noop_ok;           // sceAudio3dObjectReserve
    if (bb_nid_eq(name, "4uyHN9q4ZeU")) return (uintptr_t)sos_kernel_noop_ok;           // sceAudio3dObjectSetAttributes
    // libSceSocialScreen / SocialScreenDialog / WebBrowserDialog
    if (bb_nid_eq(name, "pI7oFSPP65A")) return (uintptr_t)sos_kernel_noop_ok;           // sceSocialScreenInitialize
    if (bb_nid_eq(name, "OVNpYTRqN74")) return (uintptr_t)sos_kernel_noop_ok;           // sceSocialScreenTerminate
    if (bb_nid_eq(name, "vtZIn9HtYbs")) return (uintptr_t)sos_kernel_noop_ok;
    if (bb_nid_eq(name, "IEzqdjIueps")) return (uintptr_t)sos_kernel_noop_ok;
    if (bb_nid_eq(name, "VMM7wQBZoBk")) return (uintptr_t)sos_kernel_noop_ok;
    if (bb_nid_eq(name, "SvdXHHt2LLE")) return (uintptr_t)sos_kernel_noop_ok;
    if (bb_nid_eq(name, "6Me4hYsy3Kc")) return (uintptr_t)sos_kernel_noop_ok;
    if (bb_nid_eq(name, "PEe0R7gBHbc")) return (uintptr_t)sos_kernel_noop_ok;           // sceSocialScreenDialogInitialize
    if (bb_nid_eq(name, "A4KPdcTIVuc")) return (uintptr_t)sos_kernel_noop_ok;           // sceSocialScreenDialogTerminate
    if (bb_nid_eq(name, "eL54zY-B+-Y")) return (uintptr_t)sos_kernel_noop_ok;           // sceSocialScreenDialogOpen
    if (bb_nid_eq(name, "4ej3RtYH320")) return (uintptr_t)sos_kernel_noop_ok;           // sceSocialScreenDialogClose
    if (bb_nid_eq(name, "WjHT5TmV0TQ")) return (uintptr_t)sos_kernel_noop_ok;           // sceSocialScreenDialogGetResult
    if (bb_nid_eq(name, "BEhMn+TyoGA")) return (uintptr_t)sos_dialog_status_none;       // sceSocialScreenDialogUpdateStatus
    if (bb_nid_eq(name, "jqb7HntFQFc")) return (uintptr_t)sos_kernel_noop_ok;           // sceWebBrowserDialogInitialize
    if (bb_nid_eq(name, "ocHtyBwHfys")) return (uintptr_t)sos_webdlg_term;              // sceWebBrowserDialogTerminate
    if (bb_nid_eq(name, "FraP7debcdg")) return (uintptr_t)sos_webdlg_open;              // sceWebBrowserDialogOpen
    if (bb_nid_eq(name, "O7dIZQrwVFY")) return (uintptr_t)sos_webdlg_open;              // sceWebBrowserDialogOpenForPredeterminedContent
    if (bb_nid_eq(name, "h1dR-t5ISgg")) return (uintptr_t)sos_webdlg_status_get;        // sceWebBrowserDialogUpdateStatus
    if (bb_nid_eq(name, "vCaW0fgVQmc")) return (uintptr_t)sos_webdlg_result;            // sceWebBrowserDialogGetResult
    if (bb_nid_eq(name, "Cya+jvTtPqg")) return (uintptr_t)sos_kernel_noop_ok;           // sceWebBrowserDialogResetCookie
    if (bb_nid_eq(name, "TZnDVkP91Rg")) return (uintptr_t)sos_kernel_noop_ok;           // sceWebBrowserDialogSetCookie
    // libSceErrorDialog / libSceSaveDataDialog / libSceSigninDialog (CommonDialog.prx & SaveData.prx)
    if (bb_nid_eq(name, "I88KChlynSs")) return (uintptr_t)sos_kernel_noop_ok;           // sceErrorDialogInitialize
    if (bb_nid_eq(name, "M2ZF-ClLhgY")) return (uintptr_t)sos_errdlg_open;              // sceErrorDialogOpen
    if (bb_nid_eq(name, "9XAxK2PMwk8")) return (uintptr_t)sos_errdlg_term;              // sceErrorDialogTerminate
    if (bb_nid_eq(name, "WWiGuh9XfgQ")) return (uintptr_t)sos_errdlg_status_get;        // sceErrorDialogUpdateStatus
    if (bb_nid_eq(name, "s9e3+YpRnzw")) return (uintptr_t)sos_kernel_noop_ok;           // sceSaveDataDialogInitialize
    if (bb_nid_eq(name, "4tPhsP6FpDI")) return (uintptr_t)sos_savedlg_open;             // sceSaveDataDialogOpen
    if (bb_nid_eq(name, "YuH2FA7azqQ")) return (uintptr_t)sos_savedlg_close;            // sceSaveDataDialogTerminate
    if (bb_nid_eq(name, "KK3Bdg1RWK0")) return (uintptr_t)sos_savedlg_status_get;       // sceSaveDataDialogUpdateStatus
    if (bb_nid_eq(name, "fH46Lag88XY")) return (uintptr_t)sos_savedlg_close;            // sceSaveDataDialogClose
    if (bb_nid_eq(name, "yEiJ-qqr6Cg")) return (uintptr_t)sos_savedlg_result;           // sceSaveDataDialogGetResult
    if (bb_nid_eq(name, "ERKzksauAJA")) return (uintptr_t)sos_savedlg_status_get;       // sceSaveDataDialogGetStatus
    if (bb_nid_eq(name, "en7gNVnh878")) return (uintptr_t)sos_savedlg_ready;            // sceSaveDataDialogIsReadyToDisplay
    if (bb_nid_eq(name, "V-uEeFKARJU")) return (uintptr_t)sos_kernel_noop_ok;           // sceSaveDataDialogProgressBarInc
    if (bb_nid_eq(name, "hay1CfTmLyA")) return (uintptr_t)sos_kernel_noop_ok;           // sceSaveDataDialogProgressBarSetValue
    if (bb_nid_eq(name, "mlYGfmqE3fQ")) return (uintptr_t)sos_kernel_noop_ok;           // sceSigninDialogInitialize
    if (bb_nid_eq(name, "JlpJVoRWv7U")) return (uintptr_t)sos_signindlg_open;           // sceSigninDialogOpen
    if (bb_nid_eq(name, "LXlmS6PvJdU")) return (uintptr_t)sos_signindlg_term;           // sceSigninDialogTerminate
    if (bb_nid_eq(name, "Bw31liTFT3A")) return (uintptr_t)sos_signindlg_status_get;     // sceSigninDialogUpdateStatus
    if (bb_nid_eq(name, "nqG7rqnYw1U")) return (uintptr_t)sos_signindlg_result;         // sceSigninDialogGetResult
    // Additional libSceAudioIn / libSceAudio3d (libfmod.prx)
    if (bb_nid_eq(name, "nya-R5gDYhM")) return (uintptr_t)sos_audioin_open_err;         // sceAudioInHqOpen
    if (bb_nid_eq(name, "pZlOm1aF3aA")) return (uintptr_t)sos_audio3d_err;
    if (bb_nid_eq(name, "ucEsi62soTo")) return (uintptr_t)sos_audio3d_err;
    if (bb_nid_eq(name, "HbxYY27lK6E")) return (uintptr_t)sos_audio3d_err;
    if (bb_nid_eq(name, "9tEwE0GV0qo")) return (uintptr_t)sos_kernel_noop_ok;           // sceAudio3dBedWrite
    if (bb_nid_eq(name, "1HXxo-+1qCw")) return (uintptr_t)sos_kernel_noop_ok;           // sceAudio3dObjectUnreserve
    if (bb_nid_eq(name, "lw0qrdSjZt8")) return (uintptr_t)sos_kernel_noop_ok;           // sceAudio3dPortAdvance
    if (bb_nid_eq(name, "YaaDbDwKpFM")) return (uintptr_t)sos_audio3d_queue_level;      // sceAudio3dPortGetQueueLevel
    if (bb_nid_eq(name, "VEVhZ9qd4ZY")) return (uintptr_t)sos_kernel_noop_ok;           // sceAudio3dPortPush
    if (bb_nid_eq(name, "Yq9bfUQ0uJg")) return (uintptr_t)sos_kernel_noop_ok;           // sceAudio3dPortSetAttribute
    // UnityNpToolkit2.prx & libSceNpToolkit2.prx offline stubs
    if (bb_nid_eq(name, "0c7HbXRKUt4")) return (uintptr_t)sos_np_create_request;        // sceNpRegisterStateCallbackForToolkit
    if (bb_nid_eq(name, "YIvqqvJyjEc")) return (uintptr_t)sos_kernel_noop_ok;           // sceNpUnregisterStateCallbackForToolkit
    if (bb_nid_eq(name, "JELHf4xPufo")) return (uintptr_t)sos_kernel_noop_ok;           // sceNpCheckCallbackForLib
    if (bb_nid_eq(name, "wuI7c7UNk0A")) return (uintptr_t)sos_kernel_noop_ok;           // sceUserServiceRegisterEventCallback
    if (bb_nid_eq(name, "spW--yoLQ9o")) return (uintptr_t)sos_kernel_noop_ok;           // sceUserServiceUnregisterEventCallback
    if (bb_nid_eq(name, "GpLQDNKICac")) return (uintptr_t)sos_np_create_request;        // sceNpCreateRequest
    if (bb_nid_eq(name, "eiqMCt9UshI")) return (uintptr_t)sos_np_create_request;        // sceNpCreateAsyncRequest
    if (bb_nid_eq(name, "S7QTn72PrDw")) return (uintptr_t)sos_kernel_noop_ok;           // sceNpDeleteRequest
    if (bb_nid_eq(name, "OzKvTvg3ZYU")) return (uintptr_t)sos_kernel_noop_ok;           // sceNpAbortRequest
    if (bb_nid_eq(name, "uqcPJLWL08M")) return (uintptr_t)sos_np_poll_async;            // sceNpPollAsync
    if (bb_nid_eq(name, "r6MyYJkryz8")) return (uintptr_t)sos_np_signed_out;            // sceNpCheckPlus
    if (bb_nid_eq(name, "Gaxrp3EWY-M")) return (uintptr_t)sos_kernel_noop_ok;           // sceNpNotifyPlusFeature
    // Remaining libSceNpToolkit2 offline stubs (Auth/Commerce/Matching2/ProfileDialog/Score/WebApi)
    if (bb_nid_eq(name, "H8wG9Bk-nPc")) return (uintptr_t)sos_np_signed_out;
    if (bb_nid_eq(name, "0aR2aWmQal4")) return (uintptr_t)sos_kernel_noop_ok;
    if (bb_nid_eq(name, "DfSCDRA3EjY")) return (uintptr_t)sos_kernel_noop_ok;
    if (bb_nid_eq(name, "m-I92Ab50W8")) return (uintptr_t)sos_kernel_noop_ok;
    if (bb_nid_eq(name, "LR5cwFMMCVE")) return (uintptr_t)sos_dialog_status_none;
    if (bb_nid_eq(name, "8rhLl1-0W-o")) return (uintptr_t)sos_kernel_noop_ok;
    if (bb_nid_eq(name, "Lg+NCE6pTwQ")) return (uintptr_t)sos_kernel_noop_ok;
    if (bb_nid_eq(name, "0Sp9vJcB1-w")) return (uintptr_t)sos_kernel_noop_ok;
    if (bb_nid_eq(name, "haVZE9FgKqE")) return (uintptr_t)sos_dialog_status_none;
    if (bb_nid_eq(name, "JzhYTP2fG18")) return (uintptr_t)sos_npwebapi_offline;
    if (bb_nid_eq(name, "asz3TtIqGF8")) return (uintptr_t)sos_npwebapi_return_id;
    if (bb_nid_eq(name, "or0e885BlXo")) return (uintptr_t)sos_kernel_noop_ok;
    if (bb_nid_eq(name, "7vjNQ6Z1op0")) return (uintptr_t)sos_np_signed_out;
    if (bb_nid_eq(name, "-f6M4caNe8k")) return (uintptr_t)sos_np_signed_out;
    if (bb_nid_eq(name, "Nz-ZE7ur32I")) return (uintptr_t)sos_np_signed_out;
    if (bb_nid_eq(name, "LhCPctIICxQ")) return (uintptr_t)sos_np_signed_out;
    if (bb_nid_eq(name, "rJNPJqDCpiI")) return (uintptr_t)sos_np_signed_out;
    if (bb_nid_eq(name, "AUVfU6byg3c")) return (uintptr_t)sos_np_signed_out;
    if (bb_nid_eq(name, "BD6kfx442Do")) return (uintptr_t)sos_np_signed_out;
    if (bb_nid_eq(name, "fQQfP87I7hs")) return (uintptr_t)sos_np_signed_out;
    if (bb_nid_eq(name, "p+2EnxmaAMM")) return (uintptr_t)sos_np_signed_out;
    if (bb_nid_eq(name, "0UMeWRGnZKA")) return (uintptr_t)sos_np_signed_out;
    if (bb_nid_eq(name, "VqZX7POg2Mk")) return (uintptr_t)sos_np_signed_out;
    if (bb_nid_eq(name, "q7GK98-nYSE")) return (uintptr_t)sos_np_signed_out;
    if (bb_nid_eq(name, "S9D8JSYIrjE")) return (uintptr_t)sos_np_signed_out;
    if (bb_nid_eq(name, "HoqTrkS9c5Q")) return (uintptr_t)sos_np_signed_out;
    if (bb_nid_eq(name, "wUmwXZHaX1w")) return (uintptr_t)sos_np_signed_out;
    if (bb_nid_eq(name, "1i7kmKbX6hk")) return (uintptr_t)sos_np_signed_out;
    if (bb_nid_eq(name, "gW8qyjYrUbk")) return (uintptr_t)sos_np_signed_out;
    if (bb_nid_eq(name, "G0pE+RNCwfk")) return (uintptr_t)sos_np_signed_out;
    if (bb_nid_eq(name, "dK8-SgYf6r4")) return (uintptr_t)sos_np_signed_out;
    if (bb_nid_eq(name, "LoVMVrijVOk")) return (uintptr_t)sos_np_signed_out;
    if (bb_nid_eq(name, "bcoVwcBjQ9E")) return (uintptr_t)sos_np_signed_out;
    if (bb_nid_eq(name, "zT0XBtgtOSI")) return (uintptr_t)sos_np_signed_out;
    if (bb_nid_eq(name, "bygbKdHmjn4")) return (uintptr_t)sos_np_signed_out;
    if (bb_nid_eq(name, "m9L3O6yst-U")) return (uintptr_t)sos_np_parental_info;         // sceNpGetParentalControlInfoA
    if (bb_nid_eq(name, "8Z2Jc5GvGDI")) return (uintptr_t)sos_np_signed_out;            // sceNpCheckNpAvailabilityA
    if (bb_nid_eq(name, "VgYczPGB5ss")) return (uintptr_t)sos_np_signed_out;            // sceNpGetUserIdByAccountId
    if (bb_nid_eq(name, "s4UEa5iBJdc")) return (uintptr_t)sos_kernel_noop_ok;
    if (bb_nid_eq(name, "+anuSx2avHQ")) return (uintptr_t)sos_kernel_noop_ok;
    if (bb_nid_eq(name, "Ubv+fP58W1U")) return (uintptr_t)sos_kernel_noop_ok;
    if (bb_nid_eq(name, "GFhVUpRmbHE")) return (uintptr_t)sos_kernel_noop_ok;
    if (bb_nid_eq(name, "IkL62FMpIpo")) return (uintptr_t)sos_np_signed_out;            // sceNpInGameMessagePrepareA
    if (bb_nid_eq(name, "PQDFxcnqxtw")) return (uintptr_t)sos_kernel_noop_ok;
    if (bb_nid_eq(name, "bMG3cVmUmuk")) return (uintptr_t)sos_kernel_noop_ok;
    // libSceNpTrophy extras
    if (bb_nid_eq(name, "aTnHs7W-9Uk")) return (uintptr_t)sos_kernel_noop_ok;           // sceNpTrophyAbortHandle
    if (bb_nid_eq(name, "cqGkYAN-gRw")) return (uintptr_t)sos_kernel_noop_ok;           // sceNpTrophyCaptureScreenshot
    if (bb_nid_eq(name, "HLwz1fRIycA")) return (uintptr_t)sos_kernel_noop_ok;           // sceNpTrophyGetGameIcon
    if (bb_nid_eq(name, "w4uMPmErD4I")) return (uintptr_t)sos_kernel_noop_ok;           // sceNpTrophyGetGroupIcon
    if (bb_nid_eq(name, "wTUwGfspKic")) return (uintptr_t)sos_kernel_noop_ok;           // sceNpTrophyGetGroupInfo
    if (bb_nid_eq(name, "eBL+l6HG9xk")) return (uintptr_t)sos_kernel_noop_ok;           // sceNpTrophyGetTrophyIcon
    if (bb_nid_eq(name, "LHuSmO3SLd8")) return (uintptr_t)sos_np_trophy_get_unlock_state; // sceNpTrophyGetTrophyUnlockState
    if (bb_nid_eq(name, "d9jpdPz5f-8")) return (uintptr_t)sos_kernel_noop_ok;           // sceNpTrophyShowTrophyList
    // libSceNpWebApi extras
    if (bb_nid_eq(name, "joRjtRXTFoc")) return (uintptr_t)sos_kernel_noop_ok;           // sceNpWebApiAddHttpRequestHeader
    if (bb_nid_eq(name, "M2BUB+DNEGE")) return (uintptr_t)sos_npwebapi_return_id;
    if (bb_nid_eq(name, "79M-JqvvGo0")) return (uintptr_t)sos_npwebapi_return_id;       // sceNpWebApiCreateHandle
    if (bb_nid_eq(name, "pfaJtb7SQ80")) return (uintptr_t)sos_kernel_noop_ok;
    if (bb_nid_eq(name, "5Mn7TYwpl30")) return (uintptr_t)sos_kernel_noop_ok;           // sceNpWebApiDeleteHandle
    if (bb_nid_eq(name, "3OnubUs02UM")) return (uintptr_t)sos_kernel_noop_ok;           // sceNpWebApiGetMemoryPoolStats
    if (bb_nid_eq(name, "jhXKGQJ4egI")) return (uintptr_t)sos_npwebapi_return_id;
    if (bb_nid_eq(name, "PqCY25FMzPs")) return (uintptr_t)sos_kernel_noop_ok;           // sceNpWebApiUnregisterExtdPushEventCallback
    // libSceInvitationDialog / NpProfileDialog / NpAuth / NpCommerce / NpMatching2 / NpScore / NpTus / NpUtility / Rtc / Http / Ssl / Net
    if (bb_nid_eq(name, "WuuUhuKOxwQ")) return (uintptr_t)sos_kernel_noop_ok;
    if (bb_nid_eq(name, "XvA5KS56wcs")) return (uintptr_t)sos_kernel_noop_ok;
    if (bb_nid_eq(name, "sAxbHhAWMXM")) return (uintptr_t)sos_kernel_noop_ok;
    if (bb_nid_eq(name, "B6HVJtDYxEE")) return (uintptr_t)sos_kernel_noop_ok;
    if (bb_nid_eq(name, "9+g9iOq+7kg")) return (uintptr_t)sos_dialog_status_none;
    if (bb_nid_eq(name, "nrQRlLKzdwE")) return (uintptr_t)sos_kernel_noop_ok;
    if (bb_nid_eq(name, "cE7wIsqXdZ8")) return (uintptr_t)sos_np_signed_out;
    if (bb_nid_eq(name, "6bwFkosYRQg")) return (uintptr_t)sos_np_create_request;
    if (bb_nid_eq(name, "qAUXQ9GdWp8")) return (uintptr_t)sos_kernel_noop_ok;
    if (bb_nid_eq(name, "CocbHVIKPE8")) return (uintptr_t)sos_np_signed_out;
    if (bb_nid_eq(name, "r42bWcQbtZY")) return (uintptr_t)sos_kernel_noop_ok;
    if (bb_nid_eq(name, "dsqCVsNM0Zg")) return (uintptr_t)sos_kernel_noop_ok;
    if (bb_nid_eq(name, "DHmwsa6S8Tc")) return (uintptr_t)sos_dialog_status_finished;
    if (bb_nid_eq(name, "16sMmVuOvgU")) return (uintptr_t)sos_kernel_noop_ok;
    if (bb_nid_eq(name, "rMyh97BU5pY")) return (uintptr_t)sos_kernel_noop_ok;
    if (bb_nid_eq(name, "NxEI1KByvCI")) return (uintptr_t)sos_kernel_noop_ok;           // sceRtcParseDateTime
    if (bb_nid_eq(name, "-PoIzr3PEk0")) return (uintptr_t)sos_kernel_noop_ok;
    // libSceNpMatching2 (18)
    if (bb_nid_eq(name, "ajvzc8e2upo")) return (uintptr_t)sos_np_signed_out;
    if (bb_nid_eq(name, "V6KSpKv9XJE")) return (uintptr_t)sos_np_signed_out;
    if (bb_nid_eq(name, "gpSAvdheZ0Q")) return (uintptr_t)sos_np_signed_out;
    if (bb_nid_eq(name, "26vWrPAWJfM")) return (uintptr_t)sos_np_signed_out;
    if (bb_nid_eq(name, "Jraxifmoet4")) return (uintptr_t)sos_np_signed_out;
    if (bb_nid_eq(name, "5lhvOqheFBA")) return (uintptr_t)sos_np_signed_out;
    if (bb_nid_eq(name, "KC+GnHzrK2o")) return (uintptr_t)sos_np_signed_out;
    if (bb_nid_eq(name, "vbtWT3lZBOM")) return (uintptr_t)sos_np_signed_out;
    if (bb_nid_eq(name, "cgQhq3E0eGo")) return (uintptr_t)sos_np_signed_out;
    if (bb_nid_eq(name, "8btynvj0KNA")) return (uintptr_t)sos_np_signed_out;
    if (bb_nid_eq(name, "GyI2f9yDUXM")) return (uintptr_t)sos_np_signed_out;
    if (bb_nid_eq(name, "gQ6cUriNpgs")) return (uintptr_t)sos_np_signed_out;
    if (bb_nid_eq(name, "uBESzz4CQws")) return (uintptr_t)sos_np_signed_out;
    if (bb_nid_eq(name, "opDpl74pi2E")) return (uintptr_t)sos_np_signed_out;
    if (bb_nid_eq(name, "Iw2h0Jrrb5U")) return (uintptr_t)sos_np_signed_out;
    if (bb_nid_eq(name, "ES3UMUWWj9U")) return (uintptr_t)sos_np_signed_out;
    if (bb_nid_eq(name, "meEjIdbjAA0")) return (uintptr_t)sos_np_signed_out;
    if (bb_nid_eq(name, "nNeC3F8-g+4")) return (uintptr_t)sos_np_signed_out;
    // libSceNpScore (10)
    if (bb_nid_eq(name, "GWnWQNXZH5M")) return (uintptr_t)sos_np_signed_out;
    if (bb_nid_eq(name, "gMbOn+-6eXA")) return (uintptr_t)sos_np_signed_out;
    if (bb_nid_eq(name, "AgcxgceaH8k")) return (uintptr_t)sos_np_signed_out;
    if (bb_nid_eq(name, "Lmtc9GljeUA")) return (uintptr_t)sos_np_signed_out;
    if (bb_nid_eq(name, "K9tlODTQx3c")) return (uintptr_t)sos_np_signed_out;
    if (bb_nid_eq(name, "3Ybj4E1qNtY")) return (uintptr_t)sos_np_signed_out;
    if (bb_nid_eq(name, "wJPWycVGzrs")) return (uintptr_t)sos_np_signed_out;
    if (bb_nid_eq(name, "oXjVieH6ZGQ")) return (uintptr_t)sos_np_signed_out;
    if (bb_nid_eq(name, "MA9vSt7JImY")) return (uintptr_t)sos_np_signed_out;
    if (bb_nid_eq(name, "nRoYV2yeUuw")) return (uintptr_t)sos_np_signed_out;
    // libSceNpTus (41)
    if (bb_nid_eq(name, "lBtrk+7lk14")) return (uintptr_t)sos_np_signed_out;
    if (bb_nid_eq(name, "-SUR+UoLS6c")) return (uintptr_t)sos_np_signed_out;
    if (bb_nid_eq(name, "2eq1bMwgZYo")) return (uintptr_t)sos_np_signed_out;
    if (bb_nid_eq(name, "wPFah4-5Xec")) return (uintptr_t)sos_np_signed_out;
    if (bb_nid_eq(name, "Nt1runsPVJc")) return (uintptr_t)sos_np_signed_out;
    if (bb_nid_eq(name, "EPeq43CQKxY")) return (uintptr_t)sos_np_signed_out;
    if (bb_nid_eq(name, "4VLlu7EIjzk")) return (uintptr_t)sos_np_signed_out;
    if (bb_nid_eq(name, "1n-dGukBgnY")) return (uintptr_t)sos_np_signed_out;
    if (bb_nid_eq(name, "3bh2aBvvmvM")) return (uintptr_t)sos_np_signed_out;
    if (bb_nid_eq(name, "iXzUOM9sXU0")) return (uintptr_t)sos_np_signed_out;
    if (bb_nid_eq(name, "xutwCvsydkk")) return (uintptr_t)sos_np_signed_out;
    if (bb_nid_eq(name, "H3uq7x0sZOI")) return (uintptr_t)sos_np_signed_out;
    if (bb_nid_eq(name, "CcIH40dYS88")) return (uintptr_t)sos_np_signed_out;
    if (bb_nid_eq(name, "yWEHUFkY1qI")) return (uintptr_t)sos_np_signed_out;
    if (bb_nid_eq(name, "iaH+Sxlw32k")) return (uintptr_t)sos_np_signed_out;
    if (bb_nid_eq(name, "1TE3OvH61qo")) return (uintptr_t)sos_np_signed_out;
    if (bb_nid_eq(name, "-LxFGYCJwww")) return (uintptr_t)sos_np_signed_out;
    if (bb_nid_eq(name, "yixh7HDKWfk")) return (uintptr_t)sos_np_signed_out;
    if (bb_nid_eq(name, "TDoqRD+CE+M")) return (uintptr_t)sos_np_signed_out;
    if (bb_nid_eq(name, "C8TY-UnQoXg")) return (uintptr_t)sos_np_signed_out;
    if (bb_nid_eq(name, "mD6s8HtMdpk")) return (uintptr_t)sos_np_signed_out;
    if (bb_nid_eq(name, "GDXlRTxgd+M")) return (uintptr_t)sos_np_signed_out;
    if (bb_nid_eq(name, "AsziNQ9X2uk")) return (uintptr_t)sos_np_signed_out;
    if (bb_nid_eq(name, "m9XZnxw9AmE")) return (uintptr_t)sos_np_signed_out;
    if (bb_nid_eq(name, "wTuuw4-6HI8")) return (uintptr_t)sos_np_signed_out;
    if (bb_nid_eq(name, "lxNDPDnWfMc")) return (uintptr_t)sos_np_signed_out;
    if (bb_nid_eq(name, "fJU2TZId210")) return (uintptr_t)sos_np_signed_out;
    if (bb_nid_eq(name, "cVeBif6zdZ4")) return (uintptr_t)sos_np_signed_out;
    if (bb_nid_eq(name, "w-c7U0MW2KY")) return (uintptr_t)sos_np_signed_out;
    if (bb_nid_eq(name, "Gjixv5hqRVY")) return (uintptr_t)sos_np_signed_out;
    if (bb_nid_eq(name, "fVvocpq4mG4")) return (uintptr_t)sos_np_signed_out;
    if (bb_nid_eq(name, "Q5uQeScvTPE")) return (uintptr_t)sos_np_signed_out;
    if (bb_nid_eq(name, "Djuj2+1VNL0")) return (uintptr_t)sos_np_signed_out;
    if (bb_nid_eq(name, "VzxN3tOouj8")) return (uintptr_t)sos_np_signed_out;
    if (bb_nid_eq(name, "kbWqOt3QjKU")) return (uintptr_t)sos_np_signed_out;
    if (bb_nid_eq(name, "cf-WMA0jYCc")) return (uintptr_t)sos_np_signed_out;
    if (bb_nid_eq(name, "1Cz0hTJFyh4")) return (uintptr_t)sos_np_signed_out;
    if (bb_nid_eq(name, "0up4MP1wNtc")) return (uintptr_t)sos_np_signed_out;
    if (bb_nid_eq(name, "oGIcxlUabSA")) return (uintptr_t)sos_np_signed_out;
    if (bb_nid_eq(name, "MGvSJEHwyL8")) return (uintptr_t)sos_np_signed_out;
    if (bb_nid_eq(name, "fcCwKpi4CbU")) return (uintptr_t)sos_np_signed_out;
    // libSceNpUtility (10)
    if (bb_nid_eq(name, "kvdMF48mB3Y")) return (uintptr_t)sos_np_signed_out;
    if (bb_nid_eq(name, "BYIZGKm6bO4")) return (uintptr_t)sos_np_signed_out;
    if (bb_nid_eq(name, "jktww3yJXnc")) return (uintptr_t)sos_np_signed_out;
    if (bb_nid_eq(name, "pLr1fEQS1z8")) return (uintptr_t)sos_np_signed_out;
    if (bb_nid_eq(name, "rAOOqDAxBIk")) return (uintptr_t)sos_np_signed_out;
    if (bb_nid_eq(name, "iCq5xW5KQW4")) return (uintptr_t)sos_np_signed_out;
    if (bb_nid_eq(name, "6p9jvljuvsw")) return (uintptr_t)sos_np_signed_out;
    if (bb_nid_eq(name, "PYFS1H70bDs")) return (uintptr_t)sos_np_signed_out;
    if (bb_nid_eq(name, "t0P5z5yuFPA")) return (uintptr_t)sos_np_signed_out;
    if (bb_nid_eq(name, "Jj4mkpFO2gE")) return (uintptr_t)sos_np_signed_out;
    // libSceHmd / HmdSetupDialog / VrTracker (no PSVR attached)
    if (bb_nid_eq(name, "s-J66ar9g50")) return (uintptr_t)sos_kernel_noop_ok;           // sceHmdInitialize315
    if (bb_nid_eq(name, "z-RMILqP6tE")) return (uintptr_t)sos_kernel_noop_ok;           // sceHmdTerminate
    if (bb_nid_eq(name, "d2g5Ij7EUzo")) return (uintptr_t)sos_hmd_no_device;            // sceHmdOpen
    if (bb_nid_eq(name, "6biw1XHTSqQ")) return (uintptr_t)sos_kernel_noop_ok;           // sceHmdClose
    if (bb_nid_eq(name, "thDt9upZlp8")) return (uintptr_t)sos_hmd_no_device;            // sceHmdGetDeviceInformation
    if (bb_nid_eq(name, "1pxQfif1rkE")) return (uintptr_t)sos_hmd_no_device;            // sceHmdGetDeviceInformationByHandle
    if (bb_nid_eq(name, "NPQwYFqi0bs")) return (uintptr_t)sos_hmd_no_device;            // sceHmdGetFieldOfView
    if (bb_nid_eq(name, "mdyFbaJj66M")) return (uintptr_t)sos_hmd_no_device;
    if (bb_nid_eq(name, "ZrV5YIqD09I")) return (uintptr_t)sos_kernel_noop_ok;
    if (bb_nid_eq(name, "OuygGEWkins")) return (uintptr_t)sos_hmd_no_device;
    if (bb_nid_eq(name, "TkcANcGM0s8")) return (uintptr_t)sos_kernel_noop_ok;
    if (bb_nid_eq(name, "z0KtN1vqF2E")) return (uintptr_t)sos_kernel_noop_ok;
    if (bb_nid_eq(name, "IWybWbR-xvA")) return (uintptr_t)sos_kernel_noop_ok;
    if (bb_nid_eq(name, "kLUAkN6a1e8")) return (uintptr_t)sos_kernel_noop_ok;
    if (bb_nid_eq(name, "E+dPfjeQLHI")) return (uintptr_t)sos_hmd_no_device;
    if (bb_nid_eq(name, "LjdLRysHU6Y")) return (uintptr_t)sos_hmd_no_device;
    if (bb_nid_eq(name, "knyIhlkpLgE")) return (uintptr_t)sos_hmd_no_device;
    if (bb_nid_eq(name, "7as0CjXW1B8")) return (uintptr_t)sos_hmd_no_device;
    if (bb_nid_eq(name, "q3e8+nEguyE")) return (uintptr_t)sos_hmd_no_device;
    if (bb_nid_eq(name, "8gH1aLgty5I")) return (uintptr_t)sos_hmd_no_device;
    if (bb_nid_eq(name, "vzMEkwBQciM")) return (uintptr_t)sos_kernel_noop_ok;
    if (bb_nid_eq(name, "iGNNpDDjcwo")) return (uintptr_t)sos_hmd_no_device;
    if (bb_nid_eq(name, "NB1Y2kA2jCY")) return (uintptr_t)sos_kernel_noop_ok;           // sceHmdSetupDialogInitialize
    if (bb_nid_eq(name, "+z4OJmFreZc")) return (uintptr_t)sos_kernel_noop_ok;           // sceHmdSetupDialogTerminate
    if (bb_nid_eq(name, "NNgiV4T+akU")) return (uintptr_t)sos_kernel_noop_ok;           // sceHmdSetupDialogOpen
    if (bb_nid_eq(name, "nmHzU4Gh0xs")) return (uintptr_t)sos_kernel_noop_ok;           // sceHmdSetupDialogClose
    if (bb_nid_eq(name, "6lVRHMV5LY0")) return (uintptr_t)sos_kernel_noop_ok;           // sceHmdSetupDialogGetResult
    if (bb_nid_eq(name, "Ud7j3+RDIBg")) return (uintptr_t)sos_dialog_status_none;       // sceHmdSetupDialogUpdateStatus
    if (bb_nid_eq(name, "QkRl7pART9M")) return (uintptr_t)sos_kernel_noop_ok;           // sceVrTrackerInit
    if (bb_nid_eq(name, "IBv4P3q1pQ0")) return (uintptr_t)sos_kernel_noop_ok;           // sceVrTrackerTerm
    if (bb_nid_eq(name, "sIh8GwcevaQ")) return (uintptr_t)sos_hmd_no_device;            // sceVrTrackerRegisterDevice
    if (bb_nid_eq(name, "Q8skQqEwn5c")) return (uintptr_t)sos_kernel_noop_ok;           // sceVrTrackerUnregisterDevice
    if (bb_nid_eq(name, "5IFOAYv-62g")) return (uintptr_t)sos_kernel_noop_ok;
    if (bb_nid_eq(name, "zvyKP0Z3UvU")) return (uintptr_t)sos_kernel_noop_ok;
    if (bb_nid_eq(name, "76OBvrrQXUc")) return (uintptr_t)sos_hmd_no_device;
    if (bb_nid_eq(name, "XoeWzXlrnMw")) return (uintptr_t)sos_kernel_noop_ok;
    if (bb_nid_eq(name, "TVegDMLaBB8")) return (uintptr_t)sos_kernel_noop_ok;
    if (bb_nid_eq(name, "gkGuO9dd57M")) return (uintptr_t)sos_kernel_noop_ok;
    if (bb_nid_eq(name, "VItTwN8DmS8")) return (uintptr_t)sos_kernel_noop_ok;
    if (bb_nid_eq(name, "K7yhYrsIBPc")) return (uintptr_t)sos_kernel_noop_ok;
    if (bb_nid_eq(name, "EUCaQtXXYNI")) return (uintptr_t)sos_kernel_noop_ok;
    if (bb_nid_eq(name, "E0P0sN-wy+4")) return (uintptr_t)sos_kernel_noop_ok;
    if (bb_nid_eq(name, "9fvHMUbsom4")) return (uintptr_t)sos_kernel_noop_ok;
    return 0;
}
