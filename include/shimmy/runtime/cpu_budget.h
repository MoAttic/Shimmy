/* SPDX-License-Identifier: MIT */
#ifndef SHIMMY_RUNTIME_CPU_BUDGET_H
#define SHIMMY_RUNTIME_CPU_BUDGET_H

/* Portable CPU and worker thread budget helpers for low-end and constrained hardware.
 *
 * Computes the real effective CPU budget available to the current process across platforms:
 *  - Linux: cgroup v2 (cpu.max) and cgroup v1 (cpu.cfs_quota_us / cpu.cfs_period_us),
 *    process CPU affinity (sched_getaffinity), and online CPUs (sysconf).
 *  - Windows: process affinity mask (GetProcessAffinityMask), Job Object CPU rate control
 *    (JobObjectCpuRateControlInformation), and logical processor count (GetSystemInfo).
 *  - Android / macOS / other POSIX: sched_getaffinity when available and sysconf. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Effective CPU count at or below which hardware is treated as low-end / constrained. */
#define SHIMMY_RUNTIME_LOW_END_CPU_THRESHOLD 2.0

/* Portable copies of Windows JOB_OBJECT_CPU_RATE_CONTROL_* flags for pure parsing/tests. */
#define SHIMMY_WIN32_JOB_CPU_RATE_ENABLE 0x00000001u
#define SHIMMY_WIN32_JOB_CPU_RATE_WEIGHT_BASED 0x00000002u
#define SHIMMY_WIN32_JOB_CPU_RATE_HARD_CAP 0x00000004u
#define SHIMMY_WIN32_JOB_CPU_RATE_MIN_MAX_RATE 0x00000010u

/** CPU budget of the current process as probed from the host. */
typedef struct {
    double online_cpus;      /* Hardware or OS reported online logical CPUs (>= 1.0). */
    double affinity_cpus;    /* CPUs permitted by process affinity mask (0.0 when unavailable). */
    double quota_cpus;       /* CPUs permitted by cgroup or Windows Job Object cap (0.0 when uncapped). */
    double effective_cpus;   /* Real effective CPU budget (> 0.0; fractional allowed, e.g. 0.25). */
    int recommended_workers; /* Recommended background worker thread count (>= 1). */
    bool is_low_end;         /* True when effective_cpus <= SHIMMY_RUNTIME_LOW_END_CPU_THRESHOLD. */
} ShimmyCpuBudget;

typedef const char *(*ShimmyRuntimeEnvGetFn)(const char *name, void *userdata);
typedef bool (*ShimmyRuntimeEnvSetFn)(const char *name, const char *value, void *userdata);

/* ---- Live runtime queries ---- */

/** Probes the current process CPU budget across OS, affinity, and container/job limits. */
void shimmy_runtime_probe_cpu_budget(ShimmyCpuBudget *out);

/** Returns the real effective CPU count available to this process (> 0.0, may be fractional). */
double shimmy_runtime_effective_cpu_count(void);

/** Returns a recommended worker thread count (>= 1) for the current process, reserving 1 core
 * for the main/render thread when possible. max_workers <= 0 applies no upper clamp. */
int shimmy_runtime_recommended_worker_threads(int max_workers);

/** Returns true when the current process runs on low-end or tightly throttled CPU hardware. */
bool shimmy_runtime_is_low_end_hardware(void);

/** Applies conservative thread-pool environment hints on low-end hardware without overwriting
 * variables already set by the user. Passing NULL probes the live budget. Returns hints set. */
int shimmy_runtime_apply_low_end_env_hints(const ShimmyCpuBudget *budget);

/* ---- Pure testable parsing and calculation helpers ---- */

/** Parses Linux cgroup v2 cpu.max text (e.g. "50000 100000" or "max 100000").
 * Returns true and writes fractional CPUs to *out_cpus when a finite positive cap is present. */
bool shimmy_runtime_parse_cgroup_v2_cpu_max(const char *text, double *out_cpus);

/** Parses Linux cgroup v1 cpu.cfs_quota_us and cpu.cfs_period_us text.
 * Returns true and writes fractional CPUs to *out_cpus when quota > 0 and period > 0. */
bool shimmy_runtime_parse_cgroup_v1_quota(const char *quota_text,
                                          const char *period_text,
                                          double *out_cpus);

/** Extracts relative cgroup v2 ("0::<path>") and cgroup v1 cpu controller paths from
 * /proc/self/cgroup text. Returns true if either path was found. */
bool shimmy_runtime_parse_proc_cgroup_path(const char *proc_self_cgroup,
                                           char *out_v2_rel,
                                           size_t v2_cap,
                                           char *out_v1_cpu_rel,
                                           size_t v1_cap);

/** Counts enabled CPU bits in a 64-bit process affinity bitmask. */
int shimmy_runtime_count_affinity_bits(uint64_t mask);

/** Interprets Windows JOBOBJECT_CPU_RATE_CONTROL_INFORMATION fields into a CPU cap.
 * cpu_rate and max_rate are in units of 1/100th of 1% (1..10000).
 * Returns true and writes *out_cpus when a hard cap or min/max cap is active. */
bool shimmy_runtime_parse_win32_cpu_rate_control(uint32_t control_flags,
                                                 uint32_t cpu_rate,
                                                 uint32_t max_rate,
                                                 double online_cpus,
                                                 double *out_cpus);

/** Computes recommended worker threads from an effective CPU budget, reserving reserved_threads
 * for foreground work and clamping to [1, max_workers] (max_workers <= 0 means unclamped).
 * Fractional low-core budgets (e.g. 0.25 core) always round up to at least 1 worker thread. */
int shimmy_runtime_compute_worker_threads(double effective_cpus,
                                          int reserved_threads,
                                          int max_workers);

/** Combines online, affinity, and quota CPU limits into a complete ShimmyCpuBudget. */
void shimmy_runtime_compute_cpu_budget(double online_cpus,
                                       double affinity_cpus,
                                       double quota_cpus,
                                       ShimmyCpuBudget *out);

/** Testable seam for shimmy_runtime_apply_low_end_env_hints using caller-supplied env hooks. */
int shimmy_runtime_apply_low_end_env_hints_with(const ShimmyCpuBudget *budget,
                                                ShimmyRuntimeEnvGetFn get_fn,
                                                ShimmyRuntimeEnvSetFn set_fn,
                                                void *userdata);

#ifdef __cplusplus
}
#endif

#endif
