// SPDX-License-Identifier: GPL-2.0-or-later
// Additional PS4 libkernel / libScePosix / libkernel_unity HLE exports
// required for Unity 2022 LTS (God of War: Sons of Sparta — CUSA57767).

#include <pthread.h>
#include <time.h>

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
    return 0;
}
