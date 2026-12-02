/* amms_bench.h - head-to-head benchmark harness.
 *
 * Runs a workload through both engines, verifies the scheduled run
 * produces exactly the same results as the naive run, and reports the
 * measured numbers. The harness never invents a gain: it prints what
 * the simulator measured, including the dense control case where the
 * expected outcome is parity. */
#ifndef AMMS_BENCH_H
#define AMMS_BENCH_H

#include "amms_types.h"
#include "amms_workload.h"
#include "amms_scheduler.h"

typedef struct {
    const char *name;
    AmmsRunStats naive;
    AmmsRunStats sched;
    double speedup; /* naive total cycles / scheduled total cycles */
    int correct;    /* scheduled results exactly equal naive results */
} AmmsBenchResult;

AmmsBenchResult amms_bench_run(AmmsWorkload *w);
void amms_bench_print_header(void);
void amms_bench_print(const AmmsBenchResult *r);

#endif /* AMMS_BENCH_H */
