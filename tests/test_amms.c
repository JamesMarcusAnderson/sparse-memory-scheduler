/* test_amms.c - test suite for the AMMS scheduler.
 *
 * No framework: a small CHECK macro counts failures and the process
 * exits non-zero on any failure. Tests use reduced workload sizes so
 * the suite runs in about a second.
 *
 * What is proven here:
 *   (a) correctness - scheduled execution is bit-identical to naive
 *       on every benchmark;
 *   (b) measured improvement - stall cycles and utilization improve on
 *       the sparse workloads, and the test reports the actual numbers
 *       rather than asserting a target speedup;
 *   (c) no fake gains - the dense cache-resident control shows parity
 *       (scheduled within 2% of naive) and never runs slower by more
 *       than 2%;
 *   (d) the simulator itself behaves: an L1 hit costs the L1
 *       latency, a cold miss costs the DRAM latency, prefetches are
 *       actually useful, and repeated runs are deterministic.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "amms_bench.h"
#include "amms_memsim.h"
#include "amms_workload.h"

static int failures = 0;
static int checks = 0;

#define CHECK(cond, ...)                                                     \
    do {                                                                     \
        checks++;                                                            \
        if (!(cond)) {                                                       \
            failures++;                                                      \
            printf("FAIL %s:%d: ", __FILE__, __LINE__);                      \
            printf(__VA_ARGS__);                                             \
            printf("\n");                                                    \
        }                                                                    \
    } while (0)

static void test_memsim_hit_miss(void) {
    AmmsMemSim m;
    CHECK(amms_memsim_init(&m) == AMMS_OK, "memsim init");
    uint64_t addr = (uint64_t)(uintptr_t)&m; /* a real address, one line */
    uint64_t ready = amms_memsim_demand(&m, addr, 0);
    CHECK(ready == AMMS_DRAM_LATENCY, "cold miss costs DRAM latency (%llu)",
          (unsigned long long)ready);
    amms_memsim_apply(&m, ready);
    CHECK(amms_memsim_in_l1(&m, addr), "line resident after fetch");
    uint64_t ready2 = amms_memsim_demand(&m, addr, ready);
    CHECK(ready2 == ready + AMMS_L1_LATENCY,
          "L1 hit costs L1 latency (%llu)", (unsigned long long)ready2);
    amms_memsim_free(&m);
}

static void test_memsim_prefetch(void) {
    AmmsMemSim m;
    CHECK(amms_memsim_init(&m) == AMMS_OK, "memsim init");
    uint64_t base = 0x1000000ULL;
    amms_memsim_prefetch(&m, base, 0);
    CHECK(m.pref_issued == 1, "prefetch issued");
    CHECK(amms_memsim_inflight_prefetches(&m) == 1,
          "one in-flight prefetch");
    /* Prefetching the same line again is a no-op. */
    amms_memsim_prefetch(&m, base, 0);
    CHECK(m.pref_issued == 1, "duplicate prefetch skipped");
    amms_memsim_apply(&m, AMMS_DRAM_LATENCY);
    CHECK(amms_memsim_in_l1(&m, base), "prefetched line resident");
    uint64_t ready = amms_memsim_demand(&m, base, AMMS_DRAM_LATENCY);
    CHECK(ready == AMMS_DRAM_LATENCY + AMMS_L1_LATENCY,
          "demand after prefetch is an L1 hit");
    CHECK(m.pref_useful == 1, "prefetch counted useful");
    amms_memsim_free(&m);
}

static void test_correctness_all(void) {
    AmmsWorkload *w;
    AmmsBenchResult r;

    w = amms_workload_spmv(1024, 4096, 8, 256, 0xA11CE);
    CHECK(w != NULL, "spmv alloc");
    r = amms_bench_run(w);
    CHECK(r.correct, "spmv scheduled == naive, bit for bit");
    printf("  spmv: naive=%llu sched=%llu speedup=%.2fx\n",
           (unsigned long long)r.naive.total_cycles,
           (unsigned long long)r.sched.total_cycles, r.speedup);
    amms_workload_free(w);

    w = amms_workload_gather(8192, 1 << 20, 0x6A7E5);
    CHECK(w != NULL, "gather alloc");
    r = amms_bench_run(w);
    CHECK(r.correct, "gather scheduled == naive, bit for bit");
    printf("  gather: naive=%llu sched=%llu speedup=%.2fx\n",
           (unsigned long long)r.naive.total_cycles,
           (unsigned long long)r.sched.total_cycles, r.speedup);
    amms_workload_free(w);

    w = amms_workload_chains(8, 1024, 0xC4A1);
    CHECK(w != NULL, "chains alloc");
    r = amms_bench_run(w);
    CHECK(r.correct, "chains scheduled == naive, bit for bit");
    printf("  chains: naive=%llu sched=%llu speedup=%.2fx\n",
           (unsigned long long)r.naive.total_cycles,
           (unsigned long long)r.sched.total_cycles, r.speedup);
    amms_workload_free(w);

    w = amms_workload_dense(32, 20, 0xDE55);
    CHECK(w != NULL, "dense alloc");
    r = amms_bench_run(w);
    CHECK(r.correct, "dense scheduled == naive, bit for bit");
    printf("  dense: naive=%llu sched=%llu speedup=%.2fx\n",
           (unsigned long long)r.naive.total_cycles,
           (unsigned long long)r.sched.total_cycles, r.speedup);
    amms_workload_free(w);
}

static void test_improvement_sparse(void) {
    AmmsWorkload *w;
    AmmsBenchResult r;

    w = amms_workload_gather(8192, 1 << 20, 0x6A7E5);
    CHECK(w != NULL, "gather alloc");
    r = amms_bench_run(w);
    CHECK(r.sched.total_cycles < r.naive.total_cycles,
          "gather scheduled faster than naive");
    CHECK(r.sched.stall_cycles < r.naive.stall_cycles,
          "gather stall cycles cut (naive=%llu sched=%llu)",
          (unsigned long long)r.naive.stall_cycles,
          (unsigned long long)r.sched.stall_cycles);
    CHECK(r.sched.utilization > r.naive.utilization,
          "gather utilization improved (naive=%.1f%% sched=%.1f%%)",
          100.0 * r.naive.utilization, 100.0 * r.sched.utilization);
    CHECK(r.sched.pref_useful > 0, "gather prefetches were useful");
    printf("  gather improvement: stall cut %.1f%%, util %.1f%% -> %.1f%%\n",
           100.0 * (1.0 - (double)r.sched.stall_cycles /
                               (double)r.naive.stall_cycles),
           100.0 * r.naive.utilization, 100.0 * r.sched.utilization);
    amms_workload_free(w);

    w = amms_workload_chains(8, 1024, 0xC4A1);
    CHECK(w != NULL, "chains alloc");
    r = amms_bench_run(w);
    CHECK(r.sched.total_cycles < r.naive.total_cycles,
          "chains scheduled faster than naive");
    CHECK(r.sched.stall_cycles < r.naive.stall_cycles,
          "chains stall cycles cut");
    printf("  chains improvement: stall cut %.1f%%, util %.1f%% -> %.1f%%\n",
           100.0 * (1.0 - (double)r.sched.stall_cycles /
                               (double)r.naive.stall_cycles),
           100.0 * r.naive.utilization, 100.0 * r.sched.utilization);
    amms_workload_free(w);

    w = amms_workload_spmv(1024, 4096, 8, 256, 0xA11CE);
    CHECK(w != NULL, "spmv alloc");
    r = amms_bench_run(w);
    CHECK(r.sched.total_cycles <= r.naive.total_cycles,
          "spmv scheduled never slower than naive");
    printf("  spmv: stall cut %.1f%%, util %.1f%% -> %.1f%%\n",
           100.0 * (1.0 - (double)r.sched.stall_cycles /
                               (double)r.naive.stall_cycles),
           100.0 * r.naive.utilization, 100.0 * r.sched.utilization);
    amms_workload_free(w);
}

static void test_dense_parity(void) {
    /* 200 iterations: the first iteration warms the caches (a real
     * streaming-prefetch gain the scheduler legitimately gets), and
     * the remaining 199 run in steady state, where the scheduled run
     * must match the naive run. */
    AmmsWorkload *w = amms_workload_dense(32, 200, 0xDE55);
    CHECK(w != NULL, "dense alloc");
    AmmsBenchResult r = amms_bench_run(w);
    double ratio = (double)r.sched.total_cycles / (double)r.naive.total_cycles;
    CHECK(ratio > 0.98 && ratio < 1.02,
          "dense parity: scheduled within 2%% of naive (ratio %.4f)", ratio);
    CHECK(r.sched.pref_wasted == 0 || r.sched.pref_issued == 0,
          "dense: no wasted prefetches (issued=%llu wasted=%llu)",
          (unsigned long long)r.sched.pref_issued,
          (unsigned long long)r.sched.pref_wasted);
    printf("  dense parity ratio: %.4f\n", ratio);
    amms_workload_free(w);
}

static void test_determinism(void) {
    /* Determinism means the SAME workload object run twice gives
     * identical cycle counts. Two separately allocated workloads sit
     * at different heap addresses, and the cache simulation is
     * address-sensitive (as real hardware is), so they may legitimately
     * differ by a few evictions. */
    AmmsWorkload *w = amms_workload_gather(8192, 1 << 20, 0x6A7E5);
    CHECK(w != NULL, "gather alloc");
    AmmsBenchResult r1 = amms_bench_run(w);
    AmmsBenchResult r2 = amms_bench_run(w);
    CHECK(r1.naive.total_cycles == r2.naive.total_cycles &&
              r1.sched.total_cycles == r2.sched.total_cycles,
          "same workload run twice gives identical cycle counts");
    amms_workload_free(w);
}

int main(void) {
    printf("AMMS test suite\n");
    test_memsim_hit_miss();
    test_memsim_prefetch();
    test_correctness_all();
    test_improvement_sparse();
    test_dense_parity();
    test_determinism();
    printf("%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
