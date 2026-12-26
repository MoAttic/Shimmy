/* SPDX-License-Identifier: MIT */
/* Cross-platform low-end hardware CPU and worker thread budget helpers. */

#include "shimmy/runtime/cpu_budget.h"
#include "shimmy_format.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <unistd.h>
#if (defined(__linux__) || defined(__ANDROID__)) && !defined(__EMSCRIPTEN__)
#include <sched.h>
#endif
#endif

/* ---- Pure parsing and calculation helpers ---- */

static const char *skip_ws(const char *p)
{
    while (p && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) {
        ++p;
    }
    return p;
}

static bool parse_i64_token(const char *s, int64_t *out, const char **end_out)
{
    if (!s) {
        return false;
    }
    s = skip_ws(s);
    if (!*s) {
        return false;
    }
    if (*s != '-' && *s != '+' && !isdigit((unsigned char)*s)) {
        return false;
    }
    errno = 0;
    char *end = NULL;
    long long v = strtoll(s, &end, 10);
    if (errno != 0 || end == s) {
        return false;
    }
    if (*end != '\0' && *end != ' ' && *end != '\t' && *end != '\r' && *end != '\n') {
        return false;
    }
    *out = (int64_t)v;
    if (end_out) {
        *end_out = end;
    }
    return true;
}

bool shimmy_runtime_parse_cgroup_v2_cpu_max(const char *text, double *out_cpus)
{
    if (!text || !out_cpus) {
        return false;
    }
    const char *p = skip_ws(text);
    if (strncmp(p, "max", 3) == 0 &&
        (p[3] == '\0' || p[3] == ' ' || p[3] == '\t' || p[3] == '\r' || p[3] == '\n')) {
        return false;
    }
    int64_t quota = 0;
    int64_t period = 0;
    const char *next = NULL;
    if (!parse_i64_token(p, &quota, &next)) {
        return false;
    }
    if (!parse_i64_token(next, &period, NULL)) {
        return false;
    }
    if (quota <= 0 || period <= 0) {
        return false;
    }
    *out_cpus = (double)quota / (double)period;
    return *out_cpus > 0.0;
}

bool shimmy_runtime_parse_cgroup_v1_quota(const char *quota_text,
                                          const char *period_text,
                                          double *out_cpus)
{
    if (!quota_text || !period_text || !out_cpus) {
        return false;
    }
    int64_t quota = 0;
    int64_t period = 0;
    if (!parse_i64_token(quota_text, &quota, NULL)) {
        return false;
    }
    if (!parse_i64_token(period_text, &period, NULL)) {
        return false;
    }
    if (quota <= 0 || period <= 0) {
        return false;
    }
    *out_cpus = (double)quota / (double)period;
    return *out_cpus > 0.0;
}

static bool controllers_include_cpu(const char *list, size_t len)
{
    size_t pos = 0;
    while (pos < len) {
        size_t start = pos;
        while (pos < len && list[pos] != ',') {
            ++pos;
        }
        size_t tok_len = pos - start;
        if (tok_len == 3 && memcmp(list + start, "cpu", 3) == 0) {
            return true;
        }
        if (pos < len && list[pos] == ',') {
            ++pos;
        }
    }
    return false;
}

/* A path that does not fit reads as empty, since a cut path names another cgroup. */
static void copy_rel_path(char *dst, size_t cap, const char *src, size_t len)
{
    while (len > 0 && (src[len - 1] == '\r' || src[len - 1] == '\n' || src[len - 1] == ' ' || src[len - 1] == '\t')) {
        --len;
    }
    if (len >= cap) {
        len = 0;
    }
    memcpy(dst, src, len);
    dst[len] = '\0';
}

bool shimmy_runtime_parse_proc_cgroup_path(const char *proc_self_cgroup,
                                           char *out_v2_rel,
                                           size_t v2_cap,
                                           char *out_v1_cpu_rel,
                                           size_t v1_cap)
{
    if (out_v2_rel && v2_cap > 0) {
        out_v2_rel[0] = '\0';
    }
    if (out_v1_cpu_rel && v1_cap > 0) {
        out_v1_cpu_rel[0] = '\0';
    }
    if (!proc_self_cgroup) {
        return false;
    }

    bool found_v2 = false;
    bool found_v1 = false;
    const char *p = proc_self_cgroup;
    while (*p) {
        const char *eol = strchr(p, '\n');
        size_t len = eol ? (size_t)(eol - p) : strlen(p);
        const char *c1 = memchr(p, ':', len);
        if (c1) {
            size_t rem1 = len - (size_t)(c1 - p) - 1;
            const char *c2 = memchr(c1 + 1, ':', rem1);
            if (c2) {
                size_t id_len = (size_t)(c1 - p);
                const char *ctrl = c1 + 1;
                size_t ctrl_len = (size_t)(c2 - ctrl);
                const char *path = c2 + 1;
                size_t path_len = len - (size_t)(path - p);
                if (!found_v2 && id_len == 1 && p[0] == '0' && ctrl_len == 0) {
                    if (out_v2_rel && v2_cap > 0) {
                        copy_rel_path(out_v2_rel, v2_cap, path, path_len);
                    }
                    found_v2 = true;
                } else if (!found_v1 && ctrl_len > 0 && controllers_include_cpu(ctrl, ctrl_len)) {
                    if (out_v1_cpu_rel && v1_cap > 0) {
                        copy_rel_path(out_v1_cpu_rel, v1_cap, path, path_len);
                    }
                    found_v1 = true;
                }
            }
        }
        if (!eol) {
            break;
        }
        p = eol + 1;
    }
    return found_v2 || found_v1;
}

int shimmy_runtime_count_affinity_bits(uint64_t mask)
{
    int count = 0;
    while (mask != 0) {
        mask &= (mask - 1u);
        count++;
    }
    return count;
}

bool shimmy_runtime_parse_win32_cpu_rate_control(uint32_t control_flags,
                                                 uint32_t cpu_rate,
                                                 uint32_t max_rate,
                                                 double online_cpus,
                                                 double *out_cpus)
{
    if (!out_cpus || !(online_cpus > 0.0)) {
        return false;
    }
    if ((control_flags & SHIMMY_WIN32_JOB_CPU_RATE_ENABLE) == 0) {
        return false;
    }
    if ((control_flags & SHIMMY_WIN32_JOB_CPU_RATE_WEIGHT_BASED) != 0) {
        return false;
    }

    uint32_t rate = 0;
    if ((control_flags & SHIMMY_WIN32_JOB_CPU_RATE_MIN_MAX_RATE) != 0) {
        rate = max_rate;
    } else if ((control_flags & SHIMMY_WIN32_JOB_CPU_RATE_HARD_CAP) != 0) {
        rate = cpu_rate;
    } else {
        return false;
    }
    if (rate == 0 || rate > 10000u) {
        return false;
    }
    *out_cpus = online_cpus * ((double)rate / 10000.0);
    return *out_cpus > 0.0;
}

int shimmy_runtime_compute_worker_threads(double effective_cpus, int reserved_threads, int max_workers)
{
    if (reserved_threads < 0) {
        reserved_threads = 0;
    }
    int workers = 1;
    if (effective_cpus > 0.0) {
        double clamped = effective_cpus > 1000000.0 ? 1000000.0 : effective_cpus;
        int whole = (int)clamped;
        if (whole - reserved_threads > 1) {
            workers = whole - reserved_threads;
        }
    }
    if (max_workers > 0 && workers > max_workers) {
        workers = max_workers;
    }
    return workers;
}

void shimmy_runtime_compute_cpu_budget(double online_cpus,
                                       double affinity_cpus,
                                       double quota_cpus,
                                       ShimmyCpuBudget *out)
{
    if (!out) {
        return;
    }
    memset(out, 0, sizeof *out);
    double online = (online_cpus > 0.0) ? online_cpus : 1.0;
    double affinity = (affinity_cpus > 0.0) ? affinity_cpus : 0.0;
    double quota = (quota_cpus > 0.0) ? quota_cpus : 0.0;

    double effective = online;
    if (affinity > 0.0 && affinity < effective) {
        effective = affinity;
    }
    if (quota > 0.0 && quota < effective) {
        effective = quota;
    }
    if (!(effective > 0.0)) {
        effective = 1.0;
    }

    out->online_cpus = online;
    out->affinity_cpus = affinity;
    out->quota_cpus = quota;
    out->effective_cpus = effective;
    out->recommended_workers = shimmy_runtime_compute_worker_threads(effective, 1, 0);
    out->is_low_end = (effective <= SHIMMY_RUNTIME_LOW_END_CPU_THRESHOLD);
}

/* ---- Platform probing ---- */

#if defined(__linux__) && !defined(__ANDROID__) && !defined(__EMSCRIPTEN__)

static bool read_small_file(const char *path, char *buf, size_t cap)
{
    if (!path || !buf || cap < 2) {
        return false;
    }
    FILE *fp = fopen(path, "r");
    if (!fp) {
        return false;
    }
    size_t n = fread(buf, 1, cap - 1, fp);
    bool closed = fclose(fp) == 0;
    buf[n] = '\0';
    return closed && n > 0;
}

/* A cgroup path below its mount, that path on disk, and one file in that folder. */
enum { CGROUP_REL_MAX = 512, CGROUP_FOLDER_MAX = 576, CGROUP_FILE_MAX = 640 };

static bool trim_last_component(char *rel)
{
    size_t len = strlen(rel);
    while (len > 1 && rel[len - 1] == '/') {
        rel[--len] = '\0';
    }
    if (len == 0 || (len == 1 && rel[0] == '/')) {
        return false;
    }
    char *slash = strrchr(rel, '/');
    if (!slash) {
        rel[0] = '\0';
        return true;
    }
    if (slash == rel) {
        rel[1] = '\0';
    } else {
        *slash = '\0';
    }
    return true;
}

static double min_positive(double a, double b)
{
    if (!(a > 0.0)) {
        return b;
    }
    if (!(b > 0.0)) {
        return a;
    }
    return a < b ? a : b;
}

/* Reads the cap of one cgroup folder. False when the folder sets none. */
typedef bool (*CgroupCapFn)(const char *folder, double *cap);

static bool cgroup_v2_cap(const char *folder, double *cap)
{
    char path[CGROUP_FILE_MAX];
    char text[128];
    return shimmy_format(path, sizeof path, "%s/cpu.max", folder) && read_small_file(path, text, sizeof text) && shimmy_runtime_parse_cgroup_v2_cpu_max(text, cap);
}

static bool cgroup_v1_cap(const char *folder, double *cap)
{
    char path[CGROUP_FILE_MAX];
    char quota[64];
    char period[64];
    if (!shimmy_format(path, sizeof path, "%s/cpu.cfs_quota_us", folder) ||
        !read_small_file(path, quota, sizeof quota)) {
        return false;
    }
    return shimmy_format(path, sizeof path, "%s/cpu.cfs_period_us", folder) &&
           read_small_file(path, period, sizeof period) &&
           shimmy_runtime_parse_cgroup_v1_quota(quota, period, cap);
}

/* The tightest cap from the cgroup rel names up to the root of its tree. 0.0 when no level sets one. */
static double probe_cgroup_tree(const char *root, const char *rel, CgroupCapFn read_cap)
{
    char at[CGROUP_REL_MAX];
    if (!shimmy_format(at, sizeof at, "%s", rel[0] ? rel : "/")) {
        return 0.0;
    }

    double best = 0.0;
    do {
        char folder[CGROUP_FOLDER_MAX];
        const char *below = strcmp(at, "/") == 0 ? "" : at;
        const char *slash = below[0] && below[0] != '/' ? "/" : "";
        double cap = 0.0;
        if (shimmy_format(folder, sizeof folder, "%s%s%s", root, slash, below) && read_cap(folder, &cap)) {
            best = min_positive(best, cap);
        }
    } while (trim_last_component(at));
    return best;
}

static double probe_linux_cgroup_quota(void)
{
    char cg[2048];
    char v2_rel[CGROUP_REL_MAX] = "";
    char v1_rel[CGROUP_REL_MAX] = "";
    if (read_small_file("/proc/self/cgroup", cg, sizeof cg)) {
        shimmy_runtime_parse_proc_cgroup_path(cg, v2_rel, sizeof v2_rel, v1_rel, sizeof v1_rel);
    }

    double best = probe_cgroup_tree("/sys/fs/cgroup", v2_rel, cgroup_v2_cap);
    best = min_positive(best, probe_cgroup_tree("/sys/fs/cgroup/cpu", v1_rel, cgroup_v1_cap));
    best = min_positive(best, probe_cgroup_tree("/sys/fs/cgroup/cpu,cpuacct", v1_rel, cgroup_v1_cap));
    return best;
}

#endif /* __linux__ && !__ANDROID__ && !__EMSCRIPTEN__ */

void shimmy_runtime_probe_cpu_budget(ShimmyCpuBudget *out)
{
    if (!out) {
        return;
    }

    double online = 1.0;
    double affinity = 0.0;
    double quota = 0.0;

#if defined(_WIN32)
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    if (si.dwNumberOfProcessors > 0)
        online = (double)si.dwNumberOfProcessors;

    DWORD_PTR proc_mask = 0;
    DWORD_PTR sys_mask = 0;
    if (GetProcessAffinityMask(GetCurrentProcess(), &proc_mask, &sys_mask) && proc_mask != 0) {
        int bits = shimmy_runtime_count_affinity_bits((uint64_t)proc_mask);
        if (bits > 0)
            affinity = (double)bits;
    }

    JOBOBJECT_CPU_RATE_CONTROL_INFORMATION info;
    memset(&info, 0, sizeof info);
    if (QueryInformationJobObject(NULL, JobObjectCpuRateControlInformation, &info, (DWORD)sizeof info, NULL)) {
        uint32_t raw_rate = (uint32_t)info.CpuRate;
        uint32_t max_rate = (raw_rate >> 16) & 0xFFFFu;
        double job_cpus = 0.0;
        if (shimmy_runtime_parse_win32_cpu_rate_control((uint32_t)info.ControlFlags, raw_rate, max_rate, online,
                                                        &job_cpus)) {
            quota = job_cpus;
        }
    }
#else
    long nproc = sysconf(_SC_NPROCESSORS_ONLN);
    if (nproc > 0) {
        online = (double)nproc;
    }

#if (defined(__linux__) || defined(__ANDROID__)) && !defined(__EMSCRIPTEN__)
    cpu_set_t set;
    CPU_ZERO(&set);
    if (sched_getaffinity(0, sizeof set, &set) == 0) {
        int aff = CPU_COUNT(&set);
        if (aff > 0) {
            affinity = (double)aff;
        }
    }
#endif

#if defined(__linux__) && !defined(__ANDROID__) && !defined(__EMSCRIPTEN__)
    quota = probe_linux_cgroup_quota();
#endif
#endif

    shimmy_runtime_compute_cpu_budget(online, affinity, quota, out);
}

double shimmy_runtime_effective_cpu_count(void)
{
    ShimmyCpuBudget budget;
    shimmy_runtime_probe_cpu_budget(&budget);
    return budget.effective_cpus;
}

int shimmy_runtime_recommended_worker_threads(int max_workers)
{
    return shimmy_runtime_compute_worker_threads(shimmy_runtime_effective_cpu_count(), 1, max_workers);
}

bool shimmy_runtime_is_low_end_hardware(void)
{
    ShimmyCpuBudget budget;
    shimmy_runtime_probe_cpu_budget(&budget);
    return budget.is_low_end;
}

/* ---- Low-end hardware environment hints ---- */

static int maybe_set_hint(const char *name,
                          const char *value,
                          ShimmyRuntimeEnvGetFn get_fn,
                          ShimmyRuntimeEnvSetFn set_fn,
                          void *userdata)
{
    const char *existing = get_fn(name, userdata);
    if (existing && existing[0] != '\0') {
        return 0;
    }
    return set_fn(name, value, userdata) ? 1 : 0;
}

int shimmy_runtime_apply_low_end_env_hints_with(const ShimmyCpuBudget *budget,
                                                ShimmyRuntimeEnvGetFn get_fn,
                                                ShimmyRuntimeEnvSetFn set_fn,
                                                void *userdata)
{
    if (!get_fn || !set_fn) {
        return 0;
    }
    ShimmyCpuBudget local;
    if (!budget) {
        shimmy_runtime_probe_cpu_budget(&local);
        budget = &local;
    }
    if (!budget->is_low_end) {
        return 0;
    }

    int workers = budget->recommended_workers > 0 ? budget->recommended_workers : 1;
    char wbuf[16];
    shimmy_format_clip(wbuf, sizeof wbuf, "%d", workers);

    int applied = 0;
    applied += maybe_set_hint("OMP_NUM_THREADS", wbuf, get_fn, set_fn, userdata);
    applied += maybe_set_hint("OPENBLAS_NUM_THREADS", wbuf, get_fn, set_fn, userdata);
    applied += maybe_set_hint("MKL_NUM_THREADS", wbuf, get_fn, set_fn, userdata);
    applied += maybe_set_hint("LP_NUM_THREADS", wbuf, get_fn, set_fn, userdata);
    applied += maybe_set_hint("MESA_GLTHREAD", "false", get_fn, set_fn, userdata);
    return applied;
}

static const char *os_env_get(const char *name, void *userdata)
{
    (void)userdata;
#if defined(_WIN32)
    /* Only whether the player set a value matters, so one that is longer than the buffer counts too. */
    static char val[256];
    DWORD n = GetEnvironmentVariableA(name, val, (DWORD)sizeof val);
    return n == 0 ? NULL : (n < sizeof val ? val : "set");
#else
    return getenv(name);
#endif
}

static bool os_env_set(const char *name, const char *value, void *userdata)
{
    (void)userdata;
#if defined(_WIN32)
    return SetEnvironmentVariableA(name, value) != 0;
#else
    /* maybe_set_hint asks first, and an empty variable counts as not set. */
    return setenv(name, value, 1) == 0;
#endif
}

int shimmy_runtime_apply_low_end_env_hints(const ShimmyCpuBudget *budget)
{
    return shimmy_runtime_apply_low_end_env_hints_with(budget, os_env_get, os_env_set, NULL);
}
