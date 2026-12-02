/* amms_memsim.h - simulated memory hierarchy.
 *
 * Two cache levels (set-associative, LRU) over a DRAM with a fixed
 * latency and a limited number of concurrent requests, which is how the
 * model expresses bandwidth. Requests are tracked as in-flight entries
 * with a ready cycle; lines are inserted into the caches only when
 * their ready cycle arrives, so a prefetch issued early cannot be
 * "used" before the data would really be there.
 *
 * The simulator distinguishes demand loads from prefetches so the
 * harness can report whether prefetches were useful or wasted: a line
 * inserted by a prefetch is flagged; a demand L1 hit on a flagged line
 * counts as useful, and evicting a flagged line before any demand hit
 * counts as wasted.
 */
#ifndef AMMS_MEMSIM_H
#define AMMS_MEMSIM_H

#include "amms_types.h"

typedef struct {
    uint64_t *tags;   /* n_sets * ways, UINT64_MAX = invalid */
    uint8_t *pref;    /* 1 if the resident line arrived via prefetch */
    uint32_t *stamp;  /* LRU timestamp per way */
    uint32_t clock;
    size_t n_sets, ways;
} AmmsCache;

typedef struct {
    AmmsCache l1, l2;
    uint64_t *if_line;   /* in-flight line addresses */
    uint64_t *if_ready;  /* ready cycle for each in-flight entry */
    uint8_t *if_pref;    /* 1 if the in-flight entry is a prefetch */
    size_t if_n, if_cap;
    uint64_t dram_free[AMMS_DRAM_SLOTS];
    uint64_t l1_hits, l2_hits, dram_reqs;
    uint64_t pref_issued, pref_useful, pref_wasted;
} AmmsMemSim;

AmmsStatus amms_memsim_init(AmmsMemSim *m);
void amms_memsim_free(AmmsMemSim *m);
/* Clear caches and counters, keep allocations, for the next run. */
void amms_memsim_reset(AmmsMemSim *m);
/* Insert every in-flight line whose ready cycle has arrived. */
void amms_memsim_apply(AmmsMemSim *m, uint64_t now);
/* Demand load at the given issue cycle. Returns the cycle the data is
 * available to the worker. */
uint64_t amms_memsim_demand(AmmsMemSim *m, uint64_t addr, uint64_t issue);
/* Prefetch at the given issue cycle. No-ops when the line is already
 * resident in L1 or already in flight. */
void amms_memsim_prefetch(AmmsMemSim *m, uint64_t addr, uint64_t issue);
/* Cycle at which the line's value is available: its in-flight ready
 * cycle, or `now` when the line is already resident. */
uint64_t amms_memsim_line_ready(AmmsMemSim *m, uint64_t addr, uint64_t now);
int amms_memsim_in_l1(AmmsMemSim *m, uint64_t addr);
size_t amms_memsim_inflight_prefetches(AmmsMemSim *m);

#endif /* AMMS_MEMSIM_H */
