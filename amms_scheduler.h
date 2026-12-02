/* amms_scheduler.h - naive and scheduled execution engines.
 *
 * Both engines walk an op trace through the simulated memory
 * hierarchy. The naive engine issues each load only when the worker
 * reaches it, so every DRAM miss stalls the worker for the full
 * latency. The scheduled engine runs a prefetch cursor ahead of the
 * worker: it issues loads for upcoming ops up to one DRAM latency of
 * compute runway ahead (dependency-aware: a load that depends on an
 * earlier load is not issued until that load's value is ready), capped
 * by the in-flight prefetch budget, and at every tile marker it
 * prefetches the tile's working set so the working set is
 * cache-resident when the worker gets there.
 *
 * The prefetch cursor never uses future knowledge it could not have:
 * every load it issues is either an address the static program
 * structure makes computable (a CSR column index stream, a sequential
 * index stream) or one whose dependency has already been satisfied.
 * Pointer-chase lookahead comes from the multi-chain interleaving of
 * the trace itself, not from peeking at future pointers.
 */
#ifndef AMMS_SCHEDULER_H
#define AMMS_SCHEDULER_H

#include "amms_types.h"
#include "amms_workload.h"

typedef struct {
    uint64_t total_cycles;
    uint64_t compute_cycles;
    uint64_t stall_cycles; /* total - compute: every non-compute cycle */
    double utilization;    /* compute / total */
    uint64_t l1_hits, l2_hits, dram_reqs;
    uint64_t pref_issued, pref_useful, pref_wasted;
} AmmsRunStats;

/* Run the naive engine over an op trace. */
AmmsRunStats amms_run_naive(const AmmsOp *ops, size_t n_ops);
/* Run the scheduled engine over an op trace, with tile working sets
 * for TILE markers (may be NULL when the trace has no TILE ops). */
AmmsRunStats amms_run_scheduled(const AmmsOp *ops, size_t n_ops,
                                const AmmsTile *tiles, size_t n_tiles);

#endif /* AMMS_SCHEDULER_H */
