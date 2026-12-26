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
#if !defined(__EMSCRIPTEN__)
#if defined(__linux__) || defined(__ANDROID__)
#define SHIMMY_HAS_AFFINITY 1
#include <sched.h>
#endif
#endif
#endif

/* ---- Pure parsing and calculation helpers ---- */

/** Numeric bounds of the parsers and the worker computation. */
enum { DECIMAL_BASE = 10, WIN32_CPU_RATE_FULL = 10000, WORKER_TEXT_BYTES = 16 };

/* Larger budgets are cut here so the conversion to int stays defined. */
static const double WORKER_CLAMP_CPUS = 1000000.0;

/* cpu.max writes this word for an uncapped group, and cgroup v1 names its controller cpu. */
static const char CPU_MAX_UNCAPPED[] = "max";
static const char CPU_CONTROLLER[] = "cpu";

/** Tells whether a character separates or ends a token. */
static bool is_blank(char c)
{
    return c != '\0' && strchr(" \t\r\n", c) != NULL;
}

/** Steps over the blanks before a token. */
static const char *skip_ws(const char *p)
{
    while (p && is_blank(*p)) {
        ++p;
    }
    return p;
}

/** Reads one signed decimal token that ends at a blank or the end. */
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
    long long v = strtoll(s, &end, DECIMAL_BASE);
    if (errno != 0 || end == s) {
        return false;
    }
    if (*end != '\0' && !is_blank(*end)) {
        return false;
    }
    *out = (int64_t)v;
    if (end_out) {
        *end_out = end;
    }
    return true;
}

/** Tells whether cpu.max text starts with the word for no cap. */
static bool is_uncapped(const char *p)
{
    size_t len = sizeof CPU_MAX_UNCAPPED - 1;
    if (strncmp(p, CPU_MAX_UNCAPPED, len) != 0) {
        return false;
    }
    return p[len] == '\0' || is_blank(p[len]);
}

bool shimmy_runtime_parse_cgroup_v2_cpu_max(const char *text, double *out_cpus)
{
    if (!text || !out_cpus) {
        return false;
    }
    const char *p = skip_ws(text);
    if (is_uncapped(p)) {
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

/** Looks for the cpu controller in a comma separated list. */
static bool controllers_include_cpu(const char *list, size_t len)
{
    size_t pos = 0;
    while (pos < len) {
        size_t start = pos;
        while (pos < len && list[pos] != ',') {
            ++pos;
        }
        size_t tok_len = pos - start;
        size_t want = sizeof CPU_CONTROLLER - 1;
        if (tok_len == want && memcmp(list + start, CPU_CONTROLLER, want) == 0) {
            return true;
        }
        if (pos < len && list[pos] == ',') {
            ++pos;
        }
    }
    return false;
}

/** A path that does not fit reads as empty, since a cut path names another cgroup. */
static void copy_rel_path(char *dst, size_t cap, const char *src, size_t len)
{
    while (len > 0 && is_blank(src[len - 1])) {
        --len;
    }
    if (len >= cap) {
        len = 0;
    }
    memcpy(dst, src, len);
    dst[len] = '\0';
}

/** The controller list and path fields of one /proc/self/cgroup line. */
typedef struct {
    size_t id_len;
    const char *ctrl;
    size_t ctrl_len;
    const char *path;
    size_t path_len;
} CgroupLine;

/** The output buffers of the two cgroup paths and which of them a line filled. */
typedef struct {
    char *v2_rel;
    size_t v2_cap;
    char *v1_rel;
    size_t v1_cap;
    bool found_v2;
    bool found_v1;
} CgroupPaths;

/** Splits an id:controllers:path line, or returns false without both colons. */
static bool split_cgroup_line(const char *p, size_t len, CgroupLine *out)
{
    const char *c1 = memchr(p, ':', len);
    if (!c1) {
        return false;
    }
    size_t rem1 = len - (size_t)(c1 - p) - 1;
    const char *c2 = memchr(c1 + 1, ':', rem1);
    if (!c2) {
        return false;
    }
    out->id_len = (size_t)(c1 - p);
    out->ctrl = c1 + 1;
    out->ctrl_len = (size_t)(c2 - out->ctrl);
    out->path = c2 + 1;
    out->path_len = len - (size_t)(out->path - p);
    return true;
}

/** Empties an output path buffer that the caller supplied. */
static void clear_rel_path(char *out, size_t cap)
{
    if (out && cap > 0) {
        out[0] = '\0';
    }
}

/** Copies the path of a line into an output buffer that the caller supplied. */
static void take_rel_path(char *out, size_t cap, const CgroupLine *line)
{
    if (out && cap > 0) {
        copy_rel_path(out, cap, line->path, line->path_len);
    }
}

/** Keeps the first cgroup v2 path and the first cgroup v1 cpu path. */
static void take_cgroup_line(CgroupPaths *paths, const char *p, size_t len)
{
    CgroupLine line;
    if (!split_cgroup_line(p, len, &line)) {
        return;
    }
    bool unified = line.id_len == 1 && p[0] == '0' && line.ctrl_len == 0;
    if (!paths->found_v2 && unified) {
        take_rel_path(paths->v2_rel, paths->v2_cap, &line);
        paths->found_v2 = true;
    } else if (!paths->found_v1 && line.ctrl_len > 0 && controllers_include_cpu(line.ctrl, line.ctrl_len)) {
        take_rel_path(paths->v1_rel, paths->v1_cap, &line);
        paths->found_v1 = true;
    }
}

bool shimmy_runtime_parse_proc_cgroup_path(const char *proc_self_cgroup,
                                           char *out_v2_rel,
                                           size_t v2_cap,
                                           char *out_v1_cpu_rel,
                                           size_t v1_cap)
{
    clear_rel_path(out_v2_rel, v2_cap);
    clear_rel_path(out_v1_cpu_rel, v1_cap);
    if (!proc_self_cgroup) {
        return false;
    }

    CgroupPaths paths = {out_v2_rel, v2_cap, out_v1_cpu_rel, v1_cap, false, false};
    const char *p = proc_self_cgroup;
    while (*p) {
        const char *eol = strchr(p, '\n');
        size_t len = eol ? (size_t)(eol - p) : strlen(p);
        take_cgroup_line(&paths, p, len);
        if (!eol) {
            break;
        }
        p = eol + 1;
    }
    return paths.found_v2 || paths.found_v1;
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
    if (rate == 0 || rate > (uint32_t)WIN32_CPU_RATE_FULL) {
        return false;
    }
    *out_cpus = online_cpus * ((double)rate / (double)WIN32_CPU_RATE_FULL);
    return *out_cpus > 0.0;
}

int shimmy_runtime_compute_worker_threads(double effective_cpus, int reserved_threads, int max_workers)
{
    if (reserved_threads < 0) {
        reserved_threads = 0;
    }
    int workers = 1;
    if (effective_cpus > 0.0) {
        double clamped = effective_cpus > WORKER_CLAMP_CPUS ? WORKER_CLAMP_CPUS : effective_cpus;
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

/** Reads a small text file whole and terminates it. */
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

/** A cgroup path below its mount, that path on disk, one file in that folder and its text. */
enum {
    CGROUP_REL_MAX = 512,
    CGROUP_FOLDER_MAX = 576,
    CGROUP_FILE_MAX = 640,
    CGROUP_CPU_MAX_BYTES = 128,
    CGROUP_VALUE_BYTES = 64,
    PROC_CGROUP_BYTES = 2048
};

/** Drops the last folder of a cgroup path until the root is reached. */
static bool trim_last_component(char *rel)
{
    size_t len = strlen(rel);
    while (len > 1 && rel[len - 1] == '/') {
        rel[--len] = '\0';
    }
    bool is_root = len == 1 && rel[0] == '/';
    if (len == 0 || is_root) {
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

/** Picks the smaller of the caps that are set. */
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

/** Reads the cap of one cgroup folder. False when the folder sets none. */
typedef bool (*CgroupCapFn)(const char *folder, double *cap);

/** Reads the cap from the cpu.max file of a folder. */
static bool cgroup_v2_cap(const char *folder, double *cap)
{
    char path[CGROUP_FILE_MAX];
    char text[CGROUP_CPU_MAX_BYTES];
    return shimmy_format(path, sizeof path, "%s/cpu.max", folder) && read_small_file(path, text, sizeof text) && shimmy_runtime_parse_cgroup_v2_cpu_max(text, cap);
}

/** Reads the cap from the quota and period files of a folder. */
static bool cgroup_v1_cap(const char *folder, double *cap)
{
    char path[CGROUP_FILE_MAX];
    char quota[CGROUP_VALUE_BYTES];
    char period[CGROUP_VALUE_BYTES];
    if (!shimmy_format(path, sizeof path, "%s/cpu.cfs_quota_us", folder) ||
        !read_small_file(path, quota, sizeof quota)) {
        return false;
    }
    return shimmy_format(path, sizeof path, "%s/cpu.cfs_period_us", folder) &&
           read_small_file(path, period, sizeof period) &&
           shimmy_runtime_parse_cgroup_v1_quota(quota, period, cap);
}

/** The tightest cap from the cgroup rel names up to the root of its tree. 0.0 when no level sets one. */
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

/** Probes the cgroup v2 and v1 trees of this process. */
static double probe_linux_cgroup_quota(void)
{
    char cg[PROC_CGROUP_BYTES];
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

#if defined(_WIN32)
/** Field layout of the job CPU rate and the size of an environment value. */
enum { WIN32_RATE_HALF_BITS = 16, WIN32_RATE_HALF_MASK = 0xFFFF, WIN32_ENV_VALUE_BYTES = 256 };
#endif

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
        uint32_t max_rate = (raw_rate >> WIN32_RATE_HALF_BITS) & (uint32_t)WIN32_RATE_HALF_MASK;
        double job_cpus = 0.0;
        if (shimmy_runtime_parse_win32_cpu_rate_control((uint32_t)info.ControlFlags, raw_rate, max_rate, online,
                                                        &job_cpus)) {
            quota = job_cpus;
        }
    }
#else
    int64_t nproc = sysconf(_SC_NPROCESSORS_ONLN);
    if (nproc > 0) {
        online = (double)nproc;
    }

#if defined(SHIMMY_HAS_AFFINITY)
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

/** Sets a hint only when the player has not set that variable. */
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
    char wbuf[WORKER_TEXT_BYTES];
    shimmy_format_clip(wbuf, sizeof wbuf, "%d", workers);

    int applied = 0;
    applied += maybe_set_hint("OMP_NUM_THREADS", wbuf, get_fn, set_fn, userdata);
    applied += maybe_set_hint("OPENBLAS_NUM_THREADS", wbuf, get_fn, set_fn, userdata);
    applied += maybe_set_hint("MKL_NUM_THREADS", wbuf, get_fn, set_fn, userdata);
    applied += maybe_set_hint("LP_NUM_THREADS", wbuf, get_fn, set_fn, userdata);
    applied += maybe_set_hint("MESA_GLTHREAD", "false", get_fn, set_fn, userdata);
    return applied;
}

/** Reads one variable from the process environment. */
static const char *os_env_get(const char *name, void *userdata)
{
    (void)userdata;
#if defined(_WIN32)
    /* Only whether the player set a value matters, so one that is longer than the buffer counts too. */
    static char val[WIN32_ENV_VALUE_BYTES];
    DWORD n = GetEnvironmentVariableA(name, val, (DWORD)sizeof val);
    if (n == 0) {
        return NULL;
    }
    return n < sizeof val ? val : "set";
#else
    return getenv(name);
#endif
}

/** Writes one variable to the process environment. */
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
