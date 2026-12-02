/* amms_bench.c - head-to-head benchmark harness. */
#include "amms_bench.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

AmmsBenchResult amms_bench_run(AmmsWorkload *w) {
    AmmsBenchResult r;
    r.name = w->name;
    r.naive = amms_run_naive(w->ops_naive, w->n_naive);
    r.sched = amms_run_scheduled(w->ops_sched, w->n_sched, w->tiles,
                                 w->n_tiles);
    r.speedup = r.sched.total_cycles
                    ? (double)r.naive.total_cycles /
                          (double)r.sched.total_cycles
                    : 0.0;
    /* Correctness: execute the real computation in both orders and
     * compare bit for bit. */
    size_t cap = 0;
    switch (w->kind) {
    case AMMS_WL_SPMV:
        cap = w->sp_rows;
        break;
    case AMMS_WL_GATHER:
        cap = w->g_n;
        break;
    case AMMS_WL_CHAINS:
        cap = 1;
        break;
    case AMMS_WL_DENSE:
        cap = w->d_dim;
        break;
    }
    int64_t *a = (int64_t *)malloc(cap * sizeof(int64_t));
    int64_t *b = (int64_t *)malloc(cap * sizeof(int64_t));
    r.correct = 0;
    if (a && b) {
        size_t la = 0, lb = 0;
        if (amms_workload_run(w, 0, a, &la) == 0 &&
            amms_workload_run(w, 1, b, &lb) == 0 && la == lb &&
            memcmp(a, b, la * sizeof(int64_t)) == 0) {
            r.correct = 1;
        }
    }
    free(a);
    free(b);
    return r;
}

void amms_bench_print_header(void) {
    printf("%-20s %12s %12s %8s %10s %10s %10s %8s\n", "workload",
           "naive cyc", "sched cyc", "speedup", "naive util", "sched util",
           "stall cut", "correct");
    printf("%-20s %12s %12s %8s %10s %10s %10s %8s\n", "--------------------",
           "------------", "------------", "--------", "----------",
           "----------", "----------", "--------");
}

void amms_bench_print(const AmmsBenchResult *r) {
    double stall_cut = r->naive.stall_cycles
                           ? 100.0 * (1.0 - (double)r->sched.stall_cycles /
                                                 (double)r->naive.stall_cycles)
                           : 0.0;
    printf("%-20s %12llu %12llu %8.2fx %9.1f%% %9.1f%% %9.1f%% %8s\n",
           r->name, (unsigned long long)r->naive.total_cycles,
           (unsigned long long)r->sched.total_cycles, r->speedup,
           100.0 * r->naive.utilization, 100.0 * r->sched.utilization,
           stall_cut, r->correct ? "yes" : "NO");
    printf("  %-18s dram reqs naive=%llu sched=%llu  prefetch "
           "issued=%llu useful=%llu wasted=%llu\n",
           "", (unsigned long long)r->naive.dram_reqs,
           (unsigned long long)r->sched.dram_reqs,
           (unsigned long long)r->sched.pref_issued,
           (unsigned long long)r->sched.pref_useful,
           (unsigned long long)r->sched.pref_wasted);
}
