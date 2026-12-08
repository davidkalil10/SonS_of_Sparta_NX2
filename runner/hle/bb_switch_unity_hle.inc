// SPDX-License-Identifier: GPL-2.0-or-later
// Additional PS4 libkernel / libScePosix / libkernel_unity HLE exports
// required for Unity 2022 LTS (God of War: Sons of Sparta — CUSA57767).

#include <pthread.h>
#include <time.h>
#include "bb_switch_cpu.h"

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

static int sos_convert_time(int64_t t, int64_t *out)
{
    if (out) *out = t;
    return 0;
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
typedef struct {
    pthread_mutex_t lock;
    pthread_cond_t cond;
    uint64_t pattern;
    int canceled;
} SosEventFlag;

static int sos_ef_create(SosEventFlag **out_ef, const char *name, uint32_t attr,
                         uint64_t init_pattern, const void *opt)
{
    (void)name; (void)attr; (void)opt;
    if (!out_ef) return (int)0x80020016u;
    SosEventFlag *ef = (SosEventFlag *)calloc(1, sizeof(*ef));
    if (!ef) return (int)0x8002000cu;
    pthread_mutex_init(&ef->lock, NULL);
    pthread_cond_init(&ef->cond, NULL);
    ef->pattern = init_pattern;
    *out_ef = ef;
    return 0;
}

static int sos_ef_delete(SosEventFlag *ef)
{
    if (!ef) return (int)0x80020016u;
    pthread_cond_destroy(&ef->cond);
    pthread_mutex_destroy(&ef->lock);
    free(ef);
    return 0;
}

static int sos_ef_set(SosEventFlag *ef, uint64_t bit_pattern)
{
    if (!ef) return (int)0x80020016u;
    pthread_mutex_lock(&ef->lock);
    ef->pattern |= bit_pattern;
    pthread_cond_broadcast(&ef->cond);
    pthread_mutex_unlock(&ef->lock);
    return 0;
}

static int sos_ef_clear(SosEventFlag *ef, uint64_t bit_pattern)
{
    if (!ef) return (int)0x80020016u;
    pthread_mutex_lock(&ef->lock);
    ef->pattern &= bit_pattern;
    pthread_mutex_unlock(&ef->lock);
    return 0;
}

static int sos_ef_cancel(SosEventFlag *ef, uint64_t set_pattern, int *num_wait_threads)
{
    if (!ef) return (int)0x80020016u;
    pthread_mutex_lock(&ef->lock);
    ef->pattern = set_pattern;
    ef->canceled = 1;
    if (num_wait_threads) *num_wait_threads = 0;
    pthread_cond_broadcast(&ef->cond);
    pthread_mutex_unlock(&ef->lock);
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
    if (!ef || !bit_pattern) return (int)0x80020016u;
    pthread_mutex_lock(&ef->lock);
    int rc = 0;
    struct timespec deadline = {0};
    int has_timeout = (timeout_us != NULL);
    if (has_timeout) {
        clock_gettime(CLOCK_REALTIME, &deadline);
        uint64_t ns = (uint64_t)deadline.tv_nsec + (uint64_t)(*timeout_us) * 1000ULL;
        deadline.tv_sec += (time_t)(ns / 1000000000ULL);
        deadline.tv_nsec = (long)(ns % 1000000000ULL);
    }
    while (!ef->canceled && !sos_ef_match(ef->pattern, bit_pattern, wait_mode)) {
        if (has_timeout) {
            int w = pthread_cond_timedwait(&ef->cond, &ef->lock, &deadline);
            if (w == ETIMEDOUT) {
                if (timeout_us) *timeout_us = 0;
                rc = (int)0x8002003cu; // SCE_KERNEL_ERROR_ETIMEDOUT
                break;
            }
        } else {
            pthread_cond_wait(&ef->cond, &ef->lock);
        }
    }
    if (ef->canceled) rc = (int)0x80020059u; // ECANCELED
    if (result_pat) *result_pat = ef->pattern;
    if (rc == 0) {
        if (wait_mode & 0x10u) ef->pattern = 0;            // CLEAR_ALL
        else if (wait_mode & 0x20u) ef->pattern &= ~bit_pattern; // CLEAR_PAT
    }
    pthread_mutex_unlock(&ef->lock);
    return rc;
}

// ---- POSIX & PS4 scePthreadSem semaphores (used by Unity IL2CPP / Boehm GC) ----
typedef struct {
    pthread_mutex_t lock;
    pthread_cond_t cond;
    int32_t value;
} SosSem;

static int sos_posix_sem_init(SosSem **out_sem, int pshared, uint32_t value)
{
    (void)pshared;
    if (!out_sem) return -1;
    SosSem *s = (SosSem *)calloc(1, sizeof(*s));
    if (!s) return -1;
    pthread_mutex_init(&s->lock, NULL);
    pthread_cond_init(&s->cond, NULL);
    s->value = (int32_t)value;
    *out_sem = s;
    return 0;
}

static int sos_posix_sem_destroy(SosSem **sem)
{
    if (!sem || !*sem) return -1;
    SosSem *s = *sem;
    pthread_cond_destroy(&s->cond);
    pthread_mutex_destroy(&s->lock);
    free(s);
    *sem = NULL;
    return 0;
}

static int sos_posix_sem_wait(SosSem **sem)
{
    if (!sem || !*sem) return -1;
    SosSem *s = *sem;
    pthread_mutex_lock(&s->lock);
    while (s->value <= 0) pthread_cond_wait(&s->cond, &s->lock);
    --s->value;
    pthread_mutex_unlock(&s->lock);
    return 0;
}

static int sos_posix_sem_trywait(SosSem **sem)
{
    if (!sem || !*sem) return -1;
    SosSem *s = *sem;
    pthread_mutex_lock(&s->lock);
    if (s->value > 0) {
        --s->value;
        pthread_mutex_unlock(&s->lock);
        return 0;
    }
    pthread_mutex_unlock(&s->lock);
    errno = EAGAIN;
    return -1;
}

static int sos_posix_sem_timedwait(SosSem **sem, const struct timespec *abstime)
{
    if (!sem || !*sem) return -1;
    SosSem *s = *sem;
    pthread_mutex_lock(&s->lock);
    int rc = 0;
    while (s->value <= 0) {
        if (abstime) {
            int w = pthread_cond_timedwait(&s->cond, &s->lock, abstime);
            if (w == ETIMEDOUT) { errno = ETIMEDOUT; rc = -1; break; }
        } else {
            pthread_cond_wait(&s->cond, &s->lock);
        }
    }
    if (rc == 0) --s->value;
    pthread_mutex_unlock(&s->lock);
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
    if (!sem || !*sem) return -1;
    SosSem *s = *sem;
    pthread_mutex_lock(&s->lock);
    ++s->value;
    pthread_cond_signal(&s->cond);
    pthread_mutex_unlock(&s->lock);
    return 0;
}

static int sos_posix_sem_getvalue(SosSem **sem, int32_t *sval)
{
    if (!sem || !*sem) return -1;
    SosSem *s = *sem;
    pthread_mutex_lock(&s->lock);
    if (sval) *sval = s->value;
    pthread_mutex_unlock(&s->lock);
    return 0;
}

static int sos_sce_pthread_sem_init(SosSem **sem, int32_t flag, uint32_t value, const char *name)
{
    (void)name;
    if (flag != 0) return (int)0x80020016u;
    return sos_posix_sem_init(sem, 0, value) == 0 ? 0 : (int)0x8002000cu;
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
    if (bb_nid_eq(name, "WkwEd3N7w0Y")) return (uintptr_t)sos_kernel_noop_ok; // sceKernelInstallExceptionHandler
    if (bb_nid_eq(name, "Qhv5ARAoOEc")) return (uintptr_t)sos_kernel_noop_ok; // sceKernelRemoveExceptionHandler
    if (bb_nid_eq(name, "il03nluKfMk")) return (uintptr_t)sos_kernel_noop_ok; // sceKernelRaiseException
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
    if (bb_nid_eq(name, "0NTHN1NKONI")) return (uintptr_t)sos_convert_time;    // sceKernelConvertLocaltimeToUtc
    if (bb_nid_eq(name, "-o5uEDpN+oY")) return (uintptr_t)sos_convert_time;    // sceKernelConvertUtcToLocaltime
    if (bb_nid_eq(name, "4fU5yvOkVG4")) return (uintptr_t)sos_kernel_noop_ok;  // sceSysmoduleGetModuleInfoForUnwind
    if (bb_nid_eq(name, "hHrGoGoNf+s")) return (uintptr_t)sos_kernel_noop_ok;  // sceSysmoduleLoadModuleInternalWithArg
    if (bb_nid_eq(name, "NWtTN10cJzE")) return (uintptr_t)sos_libc_heap_get_trace_info; // sceLibcHeapGetTraceInfo
    if (bb_nid_eq(name, "fJgP+wqifno")) return (uintptr_t)sos_discmap_block_range; // sceDiscMapRequestToBlockRangeWithoutBitmap
    if (bb_nid_eq(name, "-YTW+qXc3CQ")) return (uintptr_t)sos_kernel_noop_ok;  // sceKernelInternalMemoryGetModuleSegmentInfo
    if (bb_nid_eq(name, "RpQJJVKTiFM")) return (uintptr_t)sos_kernel_noop_ok;  // sceKernelGetModuleInfoForUnwind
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
    if (bb_nid_eq(name, "Xs9hdiD7sAA")) return (uintptr_t)sos_kernel_noop_ok; // pthread_setschedparam
    if (bb_nid_eq(name, "0D4-FVvEikw")) return (uintptr_t)sos_kernel_noop_ok; // pthread_cancel
    if (bb_nid_eq(name, "lZzFeSxPl08")) return (uintptr_t)sos_kernel_noop_ok; // pthread_setcancelstate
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
    return 0;
}
