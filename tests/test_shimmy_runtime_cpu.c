/* SPDX-License-Identifier: MIT */
/* Unit tests for shimmy_runtime portable CPU and worker thread budget helpers. */

#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include "shimmy/runtime/cpu_budget.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_checks;
static int g_failures;

static void check(int cond, const char *what)
{
    g_checks++;
    if (!cond) {
        g_failures++;
        fprintf(stderr, "FAIL: %s\n", what);
    }
}

static int near_double(double a, double b)
{
    double diff = a - b;
    if (diff < 0.0)
        diff = -diff;
    return diff < 1e-6;
}

static void test_cgroup_v2_parsing(void)
{
    double cpus = 0.0;
    check(shimmy_runtime_parse_cgroup_v2_cpu_max("50000 100000\n", &cpus) && near_double(cpus, 0.5),
          "cgroup v2 parses 0.5 core quota");
    check(shimmy_runtime_parse_cgroup_v2_cpu_max("25000 100000", &cpus) && near_double(cpus, 0.25),
          "cgroup v2 parses 0.25 core quota");
    check(shimmy_runtime_parse_cgroup_v2_cpu_max("  200000   100000 \r\n", &cpus) && near_double(cpus, 2.0),
          "cgroup v2 parses 2.0 core quota with whitespace");
    check(!shimmy_runtime_parse_cgroup_v2_cpu_max("max 100000\n", &cpus), "cgroup v2 max is uncapped");
    check(!shimmy_runtime_parse_cgroup_v2_cpu_max("0 100000\n", &cpus), "cgroup v2 zero quota refused");
    check(!shimmy_runtime_parse_cgroup_v2_cpu_max("50000 0\n", &cpus), "cgroup v2 zero period refused");
    check(!shimmy_runtime_parse_cgroup_v2_cpu_max("-1 100000\n", &cpus), "cgroup v2 negative quota refused");
    check(!shimmy_runtime_parse_cgroup_v2_cpu_max("garbage\n", &cpus), "cgroup v2 malformed refused");
    check(!shimmy_runtime_parse_cgroup_v2_cpu_max(NULL, &cpus), "cgroup v2 NULL refused");
}

static void test_cgroup_v1_parsing(void)
{
    double cpus = 0.0;
    check(shimmy_runtime_parse_cgroup_v1_quota("25000\n", "100000\n", &cpus) && near_double(cpus, 0.25),
          "cgroup v1 parses 0.25 core quota");
    check(shimmy_runtime_parse_cgroup_v1_quota("150000", "100000", &cpus) && near_double(cpus, 1.5),
          "cgroup v1 parses 1.5 core quota");
    check(!shimmy_runtime_parse_cgroup_v1_quota("-1\n", "100000\n", &cpus), "cgroup v1 -1 is uncapped");
    check(!shimmy_runtime_parse_cgroup_v1_quota("0\n", "100000\n", &cpus), "cgroup v1 zero quota refused");
    check(!shimmy_runtime_parse_cgroup_v1_quota("50000\n", "0\n", &cpus), "cgroup v1 zero period refused");
    check(!shimmy_runtime_parse_cgroup_v1_quota("abc", "100000", &cpus), "cgroup v1 invalid quota refused");
    check(!shimmy_runtime_parse_cgroup_v1_quota(NULL, "100000", &cpus), "cgroup v1 NULL refused");
}

static void test_proc_cgroup_path_parsing(void)
{
    char v2[256];
    char v1[256];

    static const char k_v2_only[] = "0::/user.slice/user-1000.slice/session-1.scope\n";
    check(shimmy_runtime_parse_proc_cgroup_path(k_v2_only, v2, sizeof v2, v1, sizeof v1), "v2 path parses");
    check(strcmp(v2, "/user.slice/user-1000.slice/session-1.scope") == 0 && v1[0] == '\0',
          "v2 path extracted cleanly");

    static const char k_hybrid[] =
        "12:cpuset:/system.slice\n"
        "5:cpu,cpuacct:/docker/container123\n"
        "0::/docker/container123\n";
    check(shimmy_runtime_parse_proc_cgroup_path(k_hybrid, v2, sizeof v2, v1, sizeof v1), "hybrid cgroup parses");
    check(strcmp(v2, "/docker/container123") == 0, "hybrid v2 path matches");
    check(strcmp(v1, "/docker/container123") == 0, "hybrid v1 cpu controller matches and ignores cpuset");

    static const char k_cpuset_only[] = "2:cpuset:/only-cpuset\n";
    check(!shimmy_runtime_parse_proc_cgroup_path(k_cpuset_only, v2, sizeof v2, v1, sizeof v1),
          "cpuset alone is not mistaken for cpu controller");

    char tiny[8];
    check(shimmy_runtime_parse_proc_cgroup_path(k_v2_only, tiny, sizeof tiny, v1, sizeof v1) && tiny[0] == '\0',
          "a path that does not fit reads as empty, never as a cut path");
}

static void test_affinity_and_win32_job_rate(void)
{
    check(shimmy_runtime_count_affinity_bits(0ULL) == 0, "empty mask has 0 bits");
    check(shimmy_runtime_count_affinity_bits(0x1ULL) == 1, "single core mask has 1 bit");
    check(shimmy_runtime_count_affinity_bits(0x3ULL) == 2, "two core mask has 2 bits");
    check(shimmy_runtime_count_affinity_bits(0x55ULL) == 4, "alternating 4-bit mask has 4 bits");
    check(shimmy_runtime_count_affinity_bits(0xFFFFFFFFFFFFFFFFULL) == 64, "full 64-bit mask has 64 bits");

    double cpus = 0.0;
    uint32_t hard = SHIMMY_WIN32_JOB_CPU_RATE_ENABLE | SHIMMY_WIN32_JOB_CPU_RATE_HARD_CAP;
    check(shimmy_runtime_parse_win32_cpu_rate_control(hard, 2500u, 0u, 4.0, &cpus) && near_double(cpus, 1.0),
          "Windows hard cap 25% of 4 cores = 1.0 CPU");
    check(shimmy_runtime_parse_win32_cpu_rate_control(hard, 625u, 0u, 4.0, &cpus) && near_double(cpus, 0.25),
          "Windows hard cap 6.25% of 4 cores = 0.25 CPU");

    uint32_t minmax = SHIMMY_WIN32_JOB_CPU_RATE_ENABLE | SHIMMY_WIN32_JOB_CPU_RATE_MIN_MAX_RATE;
    check(shimmy_runtime_parse_win32_cpu_rate_control(minmax, 0u, 5000u, 8.0, &cpus) && near_double(cpus, 4.0),
          "Windows min/max cap 50% of 8 cores = 4.0 CPUs");

    uint32_t weight = SHIMMY_WIN32_JOB_CPU_RATE_ENABLE | SHIMMY_WIN32_JOB_CPU_RATE_WEIGHT_BASED;
    check(!shimmy_runtime_parse_win32_cpu_rate_control(weight, 5u, 0u, 4.0, &cpus),
          "Windows weight-based control does not impose a hard CPU cap");
    check(!shimmy_runtime_parse_win32_cpu_rate_control(SHIMMY_WIN32_JOB_CPU_RATE_HARD_CAP, 2500u, 0u, 4.0, &cpus),
          "disabled Windows rate control is ignored");
    check(!shimmy_runtime_parse_win32_cpu_rate_control(hard, 0u, 0u, 4.0, &cpus), "zero rate is refused");
    check(!shimmy_runtime_parse_win32_cpu_rate_control(hard, 10001u, 0u, 4.0, &cpus), "rate > 10000 is refused");
}

static void test_budget_and_worker_rounding(void)
{
    /* Low core rounding: fractional cores always yield at least 1 worker thread. */
    check(shimmy_runtime_compute_worker_threads(0.25, 1, 0) == 1, "0.25 core rounds to 1 worker thread");
    check(shimmy_runtime_compute_worker_threads(0.50, 1, 0) == 1, "0.50 core rounds to 1 worker thread");
    check(shimmy_runtime_compute_worker_threads(1.00, 1, 0) == 1, "1.00 core yields 1 worker thread");
    check(shimmy_runtime_compute_worker_threads(1.75, 1, 0) == 1, "1.75 core yields 1 worker thread");
    check(shimmy_runtime_compute_worker_threads(2.00, 1, 0) == 1, "2.00 cores with 1 reserved yields 1 worker");
    check(shimmy_runtime_compute_worker_threads(4.00, 1, 0) == 3, "4.00 cores with 1 reserved yields 3 workers");
    check(shimmy_runtime_compute_worker_threads(8.00, 1, 4) == 4, "max_workers caps 8 cores to 4 workers");
    check(shimmy_runtime_compute_worker_threads(0.25, 0, 0) == 1, "0.25 core with 0 reserved still yields 1 worker");
    check(shimmy_runtime_compute_worker_threads(4.00, 0, 0) == 4, "4.00 cores with 0 reserved yields 4 workers");
    check(shimmy_runtime_compute_worker_threads(0.0, 1, 0) == 1, "zero budget still yields 1 worker");

    /* Linux cgroup-throttled container: 8 online, 4 affinity, 0.25 cgroup quota. */
    ShimmyCpuBudget b;
    shimmy_runtime_compute_cpu_budget(8.0, 4.0, 0.25, &b);
    check(near_double(b.effective_cpus, 0.25) && b.recommended_workers == 1 && b.is_low_end,
          "Linux 0.25 cgroup quota wins over affinity and online CPUs");

    /* Windows affinity-restricted + job-capped: 16 online, 2 affinity, 4.0 job cap -> 2.0 effective. */
    shimmy_runtime_compute_cpu_budget(16.0, 2.0, 4.0, &b);
    check(near_double(b.effective_cpus, 2.0) && b.recommended_workers == 1 && b.is_low_end,
          "Windows tighter affinity mask wins over higher job cap");

    /* Android 4-core little cluster with no cgroup quota: 4 online, 4 affinity, 0 quota. */
    shimmy_runtime_compute_cpu_budget(4.0, 4.0, 0.0, &b);
    check(near_double(b.effective_cpus, 4.0) && b.recommended_workers == 3 && !b.is_low_end,
          "Android 4-core path yields 4 effective CPUs and 3 workers");
}

typedef struct {
    const char *keys[16];
    char vals[16][32];
    int count;
} FakeEnv;

static const char *fake_env_get(const char *name, void *userdata)
{
    FakeEnv *env = (FakeEnv *)userdata;
    for (int i = 0; i < env->count; ++i) {
        if (strcmp(env->keys[i], name) == 0)
            return env->vals[i];
    }
    return NULL;
}

static bool fake_env_set(const char *name, const char *value, void *userdata)
{
    FakeEnv *env = (FakeEnv *)userdata;
    for (int i = 0; i < env->count; ++i) {
        if (strcmp(env->keys[i], name) == 0) {
            snprintf(env->vals[i], sizeof env->vals[i], "%s", value);
            return true;
        }
    }
    if (env->count >= 16)
        return false;
    env->keys[env->count] = name;
    snprintf(env->vals[env->count], sizeof env->vals[env->count], "%s", value);
    env->count++;
    return true;
}

static void test_low_end_env_hints(void)
{
    ShimmyCpuBudget low;
    shimmy_runtime_compute_cpu_budget(4.0, 0.0, 0.25, &low);
    FakeEnv env;
    memset(&env, 0, sizeof env);
    /* Pre-set one variable to prove user overrides are respected. */
    fake_env_set("OMP_NUM_THREADS", "2", &env);

    int applied = shimmy_runtime_apply_low_end_env_hints_with(&low, fake_env_get, fake_env_set, &env);
    check(applied == 4, "low-end env hints sets the 4 unset variables and preserves user OMP_NUM_THREADS");
    check(strcmp(fake_env_get("OMP_NUM_THREADS", &env), "2") == 0, "user OMP_NUM_THREADS is preserved");
    check(strcmp(fake_env_get("OPENBLAS_NUM_THREADS", &env), "1") == 0, "OPENBLAS_NUM_THREADS set to 1");
    check(strcmp(fake_env_get("MKL_NUM_THREADS", &env), "1") == 0, "MKL_NUM_THREADS set to 1");
    check(strcmp(fake_env_get("LP_NUM_THREADS", &env), "1") == 0, "LP_NUM_THREADS set to 1");
    check(strcmp(fake_env_get("MESA_GLTHREAD", &env), "false") == 0, "MESA_GLTHREAD disabled on low-end tier");

    ShimmyCpuBudget high;
    shimmy_runtime_compute_cpu_budget(8.0, 8.0, 0.0, &high);
    FakeEnv env2;
    memset(&env2, 0, sizeof env2);
    check(shimmy_runtime_apply_low_end_env_hints_with(&high, fake_env_get, fake_env_set, &env2) == 0,
          "high-end hardware sets no low-end env hints");
    check(env2.count == 0, "high-end env stays untouched");
}

static void test_live_probe(void)
{
    ShimmyCpuBudget live;
    shimmy_runtime_probe_cpu_budget(&live);
    check(live.online_cpus >= 1.0, "live online_cpus >= 1");
    check(live.effective_cpus > 0.0 && live.effective_cpus <= live.online_cpus + 1e-6,
          "live effective_cpus is positive and bounded by online_cpus");
    check(live.recommended_workers >= 1, "live recommended_workers >= 1");
    check(near_double(shimmy_runtime_effective_cpu_count(), live.effective_cpus),
          "effective_cpu_count matches probe");
    check(shimmy_runtime_recommended_worker_threads(2) >= 1 && shimmy_runtime_recommended_worker_threads(2) <= 2,
          "recommended_worker_threads obeys max_workers clamp");
    (void)shimmy_runtime_is_low_end_hardware();
    /* Verify live env hint call does not crash even when invoked with a high-end budget. */
    ShimmyCpuBudget noop;
    shimmy_runtime_compute_cpu_budget(8.0, 8.0, 0.0, &noop);
    check(shimmy_runtime_apply_low_end_env_hints(&noop) == 0, "live env hints no-op for non-low-end budget");

#if !defined(_WIN32)
    /* The real environment: an empty variable counts as not set and a value of the player stays. */
    ShimmyCpuBudget low;
    shimmy_runtime_compute_cpu_budget(4.0, 0.0, 0.25, &low);
    unsetenv("OPENBLAS_NUM_THREADS");
    unsetenv("LP_NUM_THREADS");
    unsetenv("MESA_GLTHREAD");
    setenv("OMP_NUM_THREADS", "", 1);
    setenv("MKL_NUM_THREADS", "6", 1);
    check(shimmy_runtime_apply_low_end_env_hints(&low) == 4, "four hints land in the real environment");
    const char *omp = getenv("OMP_NUM_THREADS");
    const char *mkl = getenv("MKL_NUM_THREADS");
    check(omp && strcmp(omp, "1") == 0, "an empty variable takes the hint that is counted");
    check(mkl && strcmp(mkl, "6") == 0, "a value of the player stays");
#endif
}

int main(void)
{
    test_cgroup_v2_parsing();
    test_cgroup_v1_parsing();
    test_proc_cgroup_path_parsing();
    test_affinity_and_win32_job_rate();
    test_budget_and_worker_rounding();
    test_low_end_env_hints();
    test_live_probe();
    printf("test_shimmy_runtime_cpu: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
