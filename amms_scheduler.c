/* amms_scheduler.c - naive and scheduled execution engines. */
#include "amms_scheduler.h"

#include "amms_memsim.h"

static AmmsRunStats collect_stats(AmmsMemSim *m, uint64_t total,
                                  uint64_t compute) {
    AmmsRunStats s;
    s.total_cycles = total;
    s.compute_cycles = compute;
    s.stall_cycles = total >= compute ? total - compute : 0;
    s.utilization = total ? (double)compute / (double)total : 0.0;
    s.l1_hits = m->l1_hits;
    s.l2_hits = m->l2_hits;
    s.dram_reqs = m->dram_reqs;
    s.pref_issued = m->pref_issued;
    s.pref_useful = m->pref_useful;
    s.pref_wasted = m->pref_wasted;
    return s;
}

AmmsRunStats amms_run_naive(const AmmsOp *ops, size_t n_ops) {
    AmmsMemSim m;
    if (amms_memsim_init(&m) != AMMS_OK) {
        AmmsRunStats s;
        s.total_cycles = 0;
        s.compute_cycles = 0;
        s.stall_cycles = 0;
        s.utilization = 0.0;
        s.l1_hits = s.l2_hits = s.dram_reqs = 0;
        s.pref_issued = s.pref_useful = s.pref_wasted = 0;
        return s;
    }
    uint64_t cur = 0;
    uint64_t compute = 0;
    for (size_t i = 0; i < n_ops; i++) {
        const AmmsOp *op = &ops[i];
        amms_memsim_apply(&m, cur);
        if (op->kind == AMMS_OP_LOAD) {
            cur = amms_memsim_demand(&m, op->addr, cur);
            amms_memsim_apply(&m, cur);
        } else if (op->kind == AMMS_OP_COMPUTE) {
            cur += op->cycles;
            compute += op->cycles;
            amms_memsim_apply(&m, cur);
        }
        /* TILE markers are scheduling hints only; the naive engine
         * ignores them. */
    }
    AmmsRunStats s = collect_stats(&m, cur, compute);
    amms_memsim_free(&m);
    return s;
}

/* The prefetch cursor: runs ahead of the worker, issuing prefetches
 * for upcoming loads. `cursor` and `cursor_compute` are the cursor's
 * position and its accumulated compute runway; `worker_compute` is
 * the worker's accumulated compute. The cursor advances while it is
 * less than one DRAM latency of compute ahead of the worker, and
 * never holds more than the prefetch budget in flight. */
typedef struct {
    AmmsMemSim *mem;
    const AmmsOp *ops;
    size_t n_ops;
    const AmmsTile *tiles;
    size_t n_tiles;
    size_t cursor;
    uint64_t cursor_compute;
} AmmsCursor;

static void cursor_advance(AmmsCursor *c, size_t worker_idx,
                           uint64_t worker_compute, uint64_t now) {
    while (c->cursor < c->n_ops) {
        if (c->cursor > worker_idx &&
            c->cursor_compute >= worker_compute + AMMS_PREFETCH_RUNWAY) {
            break; /* already a full DRAM latency ahead */
        }
        const AmmsOp *op = &c->ops[c->cursor];
        if (op->kind == AMMS_OP_COMPUTE) {
            c->cursor_compute += op->cycles;
            c->cursor++;
            continue;
        }
        if (op->kind == AMMS_OP_TILE) {
            /* Prefetch the tile working set, as far as the budget
             * allows. Lines the budget cannot cover are picked up
             * individually when the cursor passes their loads. */
            if (op->tile >= 0 && (size_t)op->tile < c->n_tiles) {
                const AmmsTile *t = &c->tiles[op->tile];
                for (size_t i = 0; i < t->n_lines; i++) {
                    if (amms_memsim_inflight_prefetches(c->mem) >=
                        AMMS_PREFETCH_BUDGET) {
                        break;
                    }
                    amms_memsim_prefetch(c->mem,
                                         t->lines[i] * AMMS_LINE_BYTES, now);
                }
            }
            c->cursor++;
            continue;
        }
        /* LOAD: park here while the prefetch budget is full. */
        if (amms_memsim_inflight_prefetches(c->mem) >=
            AMMS_PREFETCH_BUDGET) {
            break;
        }
        if (amms_memsim_in_l1(c->mem, op->addr)) {
            c->cursor++;
            continue;
        }
        uint64_t issue = now;
        if (op->depends >= 0) {
            /* Dependency-aware: do not issue until the load this
             * address depends on has delivered its value. */
            uint64_t dep_ready = amms_memsim_line_ready(
                c->mem, c->ops[op->depends].addr, now);
            if (dep_ready > issue) {
                issue = dep_ready;
            }
        }
        amms_memsim_prefetch(c->mem, op->addr, issue);
        c->cursor++;
    }
}

AmmsRunStats amms_run_scheduled(const AmmsOp *ops, size_t n_ops,
                                const AmmsTile *tiles, size_t n_tiles) {
    AmmsMemSim m;
    if (amms_memsim_init(&m) != AMMS_OK) {
        AmmsRunStats s;
        s.total_cycles = 0;
        s.compute_cycles = 0;
        s.stall_cycles = 0;
        s.utilization = 0.0;
        s.l1_hits = s.l2_hits = s.dram_reqs = 0;
        s.pref_issued = s.pref_useful = s.pref_wasted = 0;
        return s;
    }
    AmmsCursor cur_cursor;
    cur_cursor.mem = &m;
    cur_cursor.ops = ops;
    cur_cursor.n_ops = n_ops;
    cur_cursor.tiles = tiles;
    cur_cursor.n_tiles = n_tiles;
    cur_cursor.cursor = 0;
    cur_cursor.cursor_compute = 0;

    uint64_t cur = 0;
    uint64_t compute = 0;
    uint64_t worker_compute = 0;
    for (size_t i = 0; i < n_ops; i++) {
        cursor_advance(&cur_cursor, i, worker_compute, cur);
        const AmmsOp *op = &ops[i];
        amms_memsim_apply(&m, cur);
        if (op->kind == AMMS_OP_LOAD) {
            cur = amms_memsim_demand(&m, op->addr, cur);
            amms_memsim_apply(&m, cur);
        } else if (op->kind == AMMS_OP_COMPUTE) {
            cur += op->cycles;
            compute += op->cycles;
            worker_compute += op->cycles;
            amms_memsim_apply(&m, cur);
        }
        /* TILE markers need no worker action. */
    }
    AmmsRunStats s = collect_stats(&m, cur, compute);
    amms_memsim_free(&m);
    return s;
}
