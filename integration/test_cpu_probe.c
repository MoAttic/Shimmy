/* SPDX-License-Identifier: MIT */
/* The CPU budget of the machine that runs this, and the hints in the real environment. */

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

static void test_probe(void)
{
    ShimmyCpuBudget live;
    shimmy_runtime_probe_cpu_budget(&live);
    check(live.online_cpus >= 1.0, "live online_cpus >= 1");
    check(live.effective_cpus > 0.0 && live.effective_cpus <= live.online_cpus + 1e-6,
          "live effective_cpus is positive and bounded by online_cpus");
    check(live.recommended_workers >= 1, "live recommended_workers >= 1");
    double again = shimmy_runtime_effective_cpu_count() - live.effective_cpus;
    check(again < 1e-6 && again > -1e-6, "effective_cpu_count matches probe");
    int workers = shimmy_runtime_recommended_worker_threads(2);
    check(workers >= 1 && workers <= 2, "recommended_worker_threads obeys max_workers clamp");
    check(shimmy_runtime_is_low_end_hardware() == live.is_low_end, "the low end answer matches the probe");
}

static void test_environment(void)
{
    ShimmyCpuBudget high;
    shimmy_runtime_compute_cpu_budget(8.0, 8.0, 0.0, &high);
    check(shimmy_runtime_apply_low_end_env_hints(&high) == 0, "live env hints no-op for non-low-end budget");

#if !defined(_WIN32)
    /* An empty variable counts as not set and a value of the player stays. */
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
    test_probe();
    test_environment();
    printf("integration_cpu_probe: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
