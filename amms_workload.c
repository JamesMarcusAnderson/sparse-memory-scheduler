/* amms_workload.c - sparse workload generators and verification runs. */
#include "amms_workload.h"

#include <stdlib.h>
#include <string.h>

#include "amms_prng.h"

/* ------------------------------------------------------------------ */
/* Growable op list                                                    */
/* ------------------------------------------------------------------ */

typedef struct {
    AmmsOp *ops;
    size_t n, cap;
} OpList;

static int oplist_push(OpList *l, AmmsOp op) {
    if (l->n == l->cap) {
        size_t ncap = l->cap ? l->cap * 2 : 1024;
        AmmsOp *nops = (AmmsOp *)realloc(l->ops, ncap * sizeof(AmmsOp));
        if (!nops) {
            return 0;
        }
        l->ops = nops;
        l->cap = ncap;
    }
    l->ops[l->n++] = op;
    return 1;
}

static AmmsOp op_load(uint64_t addr, int32_t depends) {
    AmmsOp op;
    op.kind = AMMS_OP_LOAD;
    op.addr = addr;
    op.depends = depends;
    op.cycles = 0;
    op.tile = -1;
    return op;
}

static AmmsOp op_compute(uint32_t cycles) {
    AmmsOp op;
    op.kind = AMMS_OP_COMPUTE;
    op.addr = 0;
    op.depends = -1;
    op.cycles = cycles;
    op.tile = -1;
    return op;
}

static AmmsOp op_tile(int32_t tile) {
    AmmsOp op;
    op.kind = AMMS_OP_TILE;
    op.addr = 0;
    op.depends = -1;
    op.cycles = 0;
    op.tile = tile;
    return op;
}

static int cmp_u64(const void *a, const void *b) {
    uint64_t x = *(const uint64_t *)a;
    uint64_t y = *(const uint64_t *)b;
    return (x > y) - (x < y);
}

/* Collect the unique cache lines of the x-vector touched by one tile's
 * rows into tiles[t]. The tile is a consecutive run of rows; with a
 * clustered matrix the union is small, which is what makes the tile
 * cache-resident. */
static int build_tile_ws(AmmsWorkload *w, size_t tile, size_t r0,
                         size_t r1) {
    size_t max = (r1 - r0) * w->sp_nnz_per_row;
    uint64_t *lines = (uint64_t *)malloc(max * sizeof(uint64_t));
    if (!lines) {
        return 0;
    }
    size_t n = 0;
    for (size_t r = r0; r < r1; r++) {
        for (size_t k = w->sp_row_ptr[r]; k < w->sp_row_ptr[r + 1]; k++) {
            uint64_t addr = (uint64_t)(uintptr_t)&w->sp_x[w->sp_col[k]];
            lines[n++] = addr / AMMS_LINE_BYTES;
        }
    }
    qsort(lines, n, sizeof(uint64_t), cmp_u64);
    size_t uniq = 0;
    for (size_t i = 0; i < n; i++) {
        if (i == 0 || lines[i] != lines[i - 1]) {
            lines[uniq++] = lines[i];
        }
    }
    w->tiles[tile].lines = lines;
    w->tiles[tile].n_lines = uniq;
    return 1;
}

static AmmsWorkload *workload_new(AmmsWlKind kind, const char *name) {
    AmmsWorkload *w = (AmmsWorkload *)calloc(1, sizeof(AmmsWorkload));
    if (!w) {
        return NULL;
    }
    w->kind = kind;
    w->name = name;
    return w;
}

void amms_workload_free(AmmsWorkload *w) {
    if (!w) {
        return;
    }
    free(w->ops_naive);
    free(w->ops_sched);
    if (w->tiles) {
        for (size_t t = 0; t < w->n_tiles; t++) {
            free(w->tiles[t].lines);
        }
        free(w->tiles);
    }
    free(w->sp_row_ptr);
    free(w->sp_col);
    free(w->sp_val);
    free(w->sp_x);
    free(w->sp_y);
    free(w->g_idx);
    free(w->g_x);
    free(w->g_y);
    if (w->ch_order) {
        for (size_t c = 0; c < w->ch_nchains; c++) {
            free(w->ch_order[c]);
        }
        free(w->ch_order);
    }
    free(w->ch_nodes);
    free(w->d_a);
    free(w->d_x);
    free(w->d_y);
    free(w);
}

/* ------------------------------------------------------------------ */
/* SPMV: clustered CSR matrix                                          */
/* ------------------------------------------------------------------ */

AmmsWorkload *amms_workload_spmv(size_t rows, size_t cols, size_t nnz_per_row,
                                 size_t tile_rows, uint64_t seed) {
    AmmsWorkload *w = workload_new(AMMS_WL_SPMV, "spmv-clustered-csr");
    if (!w) {
        return NULL;
    }
    w->sp_rows = rows;
    w->sp_cols = cols;
    w->sp_nnz_per_row = nnz_per_row;
    size_t nnz = rows * nnz_per_row;
    w->sp_row_ptr = (size_t *)malloc((rows + 1) * sizeof(size_t));
    w->sp_col = (int32_t *)malloc(nnz * sizeof(int32_t));
    w->sp_val = (int64_t *)malloc(nnz * sizeof(int64_t));
    w->sp_x = (int64_t *)malloc(cols * sizeof(int64_t));
    w->sp_y = (int64_t *)malloc(rows * sizeof(int64_t));
    if (!w->sp_row_ptr || !w->sp_col || !w->sp_val || !w->sp_x || !w->sp_y) {
        amms_workload_free(w);
        return NULL;
    }
    AmmsPrng prng;
    amms_prng_seed(&prng, seed);
    for (size_t i = 0; i < cols; i++) {
        w->sp_x[i] = amms_prng_range(&prng, -9, 9);
    }
    /* Clustered columns: the cluster center drifts slowly with the row
     * index, like a mesh matrix, so consecutive rows share a narrow
     * column range and a tile's working set stays small. */
    for (size_t r = 0; r < rows; r++) {
        w->sp_row_ptr[r] = r * nnz_per_row;
        int64_t center = (int64_t)((r * cols) / rows);
        center += amms_prng_range(&prng, -64, 64);
        for (size_t j = 0; j < nnz_per_row; j++) {
            size_t k = r * nnz_per_row + j;
            int64_t col = center + amms_prng_range(&prng, -128, 128);
            if (col < 0) {
                col = 0;
            }
            if (col >= (int64_t)cols) {
                col = (int64_t)cols - 1;
            }
            w->sp_col[k] = (int32_t)col;
            w->sp_val[k] = amms_prng_range(&prng, 1, 9);
        }
    }
    w->sp_row_ptr[rows] = nnz;

    size_t n_tiles = (rows + tile_rows - 1) / tile_rows;
    w->n_tiles = n_tiles;
    w->tiles = (AmmsTile *)calloc(n_tiles, sizeof(AmmsTile));
    if (!w->tiles) {
        amms_workload_free(w);
        return NULL;
    }
    for (size_t t = 0; t < n_tiles; t++) {
        size_t r0 = t * tile_rows;
        size_t r1 = r0 + tile_rows;
        if (r1 > rows) {
            r1 = rows;
        }
        if (!build_tile_ws(w, t, r0, r1)) {
            amms_workload_free(w);
            return NULL;
        }
    }

    /* Naive op list: rows in natural order. Scheduled list: identical
     * row order (tiles are consecutive row ranges) with a TILE marker
     * at each tile start, which is where the scheduler prefetches the
     * tile working set. The difference is the scheduling, not the
     * math: every row accumulates in the same order either way. */
    OpList naive = {0};
    OpList sched = {0};
    for (size_t r = 0; r < rows; r++) {
        size_t t = r / tile_rows;
        if (r % tile_rows == 0) {
            if (!oplist_push(&sched, op_tile((int32_t)t))) {
                goto fail;
            }
        }
        for (size_t k = w->sp_row_ptr[r]; k < w->sp_row_ptr[r + 1]; k++) {
            int32_t col_op_naive = (int32_t)naive.n;
            int32_t col_op_sched = (int32_t)sched.n;
            if (!oplist_push(&naive,
                             op_load((uint64_t)(uintptr_t)&w->sp_col[k], -1))) {
                goto fail;
            }
            if (!oplist_push(&sched,
                             op_load((uint64_t)(uintptr_t)&w->sp_col[k], -1))) {
                goto fail;
            }
            if (!oplist_push(&naive,
                             op_load((uint64_t)(uintptr_t)&w->sp_val[k], -1))) {
                goto fail;
            }
            if (!oplist_push(&sched,
                             op_load((uint64_t)(uintptr_t)&w->sp_val[k], -1))) {
                goto fail;
            }
            /* The x load depends on the column index load of the same
             * entry: the scheduler may not issue it until the index
             * value is known. */
            if (!oplist_push(
                    &naive,
                    op_load((uint64_t)(uintptr_t)&w->sp_x[w->sp_col[k]],
                            col_op_naive))) {
                goto fail;
            }
            if (!oplist_push(
                    &sched,
                    op_load((uint64_t)(uintptr_t)&w->sp_x[w->sp_col[k]],
                            col_op_sched))) {
                goto fail;
            }
            if (!oplist_push(&naive, op_compute(2))) {
                goto fail;
            }
            if (!oplist_push(&sched, op_compute(2))) {
                goto fail;
            }
        }
    }
    w->ops_naive = naive.ops;
    w->n_naive = naive.n;
    w->ops_sched = sched.ops;
    w->n_sched = sched.n;
    return w;

fail:
    free(naive.ops);
    free(sched.ops);
    amms_workload_free(w);
    return NULL;
}

/* ------------------------------------------------------------------ */
/* GATHER: irregular index stream over a large vector                  */
/* ------------------------------------------------------------------ */

AmmsWorkload *amms_workload_gather(size_t n, size_t xn, uint64_t seed) {
    AmmsWorkload *w = workload_new(AMMS_WL_GATHER, "gather-irregular");
    if (!w) {
        return NULL;
    }
    w->g_n = n;
    w->g_xn = xn;
    w->g_idx = (int32_t *)malloc(n * sizeof(int32_t));
    w->g_x = (int64_t *)malloc(xn * sizeof(int64_t));
    w->g_y = (int64_t *)malloc(n * sizeof(int64_t));
    if (!w->g_idx || !w->g_x || !w->g_y) {
        amms_workload_free(w);
        return NULL;
    }
    AmmsPrng prng;
    amms_prng_seed(&prng, seed);
    for (size_t i = 0; i < xn; i++) {
        w->g_x[i] = amms_prng_range(&prng, -1000, 1000);
    }
    for (size_t i = 0; i < n; i++) {
        w->g_idx[i] = (int32_t)amms_prng_below(&prng, xn);
    }
    OpList list = {0};
    for (size_t i = 0; i < n; i++) {
        int32_t idx_op = (int32_t)list.n;
        if (!oplist_push(&list,
                         op_load((uint64_t)(uintptr_t)&w->g_idx[i], -1))) {
            free(list.ops);
            amms_workload_free(w);
            return NULL;
        }
        /* The x load depends on the index load: the address is not
         * known until the index value arrives. */
        if (!oplist_push(
                &list,
                op_load((uint64_t)(uintptr_t)&w->g_x[w->g_idx[i]], idx_op))) {
            free(list.ops);
            amms_workload_free(w);
            return NULL;
        }
        if (!oplist_push(&list, op_compute(2))) {
            free(list.ops);
            amms_workload_free(w);
            return NULL;
        }
    }
    /* The scheduled list is the same order; the scheduler's prefetch
     * cursor does the work. */
    w->ops_naive = list.ops;
    w->n_naive = list.n;
    w->ops_sched = (AmmsOp *)malloc(list.n * sizeof(AmmsOp));
    if (!w->ops_sched) {
        amms_workload_free(w);
        return NULL;
    }
    memcpy(w->ops_sched, list.ops, list.n * sizeof(AmmsOp));
    w->n_sched = list.n;
    return w;
}

/* ------------------------------------------------------------------ */
/* CHAINS: pointer-chase traversal over shuffled linked lists         */
/* ------------------------------------------------------------------ */

AmmsWorkload *amms_workload_chains(size_t nchains, size_t nnodes,
                                  uint64_t seed) {
    AmmsWorkload *w = workload_new(AMMS_WL_CHAINS, "pointer-chase");
    if (!w) {
        return NULL;
    }
    w->ch_nchains = nchains;
    w->ch_nnodes = nnodes;
    size_t total = nchains * nnodes;
    w->ch_nodes = (AmmsNode *)calloc(total, sizeof(AmmsNode));
    w->ch_order = (int32_t **)malloc(nchains * sizeof(int32_t *));
    if (!w->ch_nodes || !w->ch_order) {
        amms_workload_free(w);
        return NULL;
    }
    AmmsPrng prng;
    amms_prng_seed(&prng, seed);
    for (size_t c = 0; c < nchains; c++) {
        w->ch_order[c] = (int32_t *)malloc(nnodes * sizeof(int32_t));
        if (!w->ch_order[c]) {
            amms_workload_free(w);
            return NULL;
        }
        for (size_t i = 0; i < nnodes; i++) {
            w->ch_order[c][i] = (int32_t)i;
        }
        /* Shuffle the traversal order inside the chain so the chase
         * jumps irregularly through memory instead of streaming. */
        for (size_t i = nnodes - 1; i > 0; i--) {
            size_t j = amms_prng_below(&prng, i + 1);
            int32_t tmp = w->ch_order[c][i];
            w->ch_order[c][i] = w->ch_order[c][j];
            w->ch_order[c][j] = tmp;
        }
        for (size_t s = 0; s < nnodes; s++) {
            size_t node = (size_t)w->ch_order[c][s];
            size_t gi = c * nnodes + node;
            w->ch_nodes[gi].val = amms_prng_range(&prng, 1, 9);
            w->ch_nodes[gi].next =
                (s + 1 < nnodes)
                    ? (int32_t)(c * nnodes + (size_t)w->ch_order[c][s + 1])
                    : -1;
        }
    }

    /* Naive: one chain at a time, in traversal order. Each load
     * depends on the previous node's pointer load. */
    OpList naive = {0};
    for (size_t c = 0; c < nchains; c++) {
        int32_t prev_op = -1;
        for (size_t s = 0; s < nnodes; s++) {
            size_t gi = c * nnodes + (size_t)w->ch_order[c][s];
            int32_t this_op = (int32_t)naive.n;
            if (!oplist_push(
                    &naive,
                    op_load((uint64_t)(uintptr_t)&w->ch_nodes[gi], prev_op))) {
                free(naive.ops);
                amms_workload_free(w);
                return NULL;
            }
            if (!oplist_push(&naive, op_compute(8))) {
                free(naive.ops);
                amms_workload_free(w);
                return NULL;
            }
            prev_op = this_op;
        }
    }
    /* Scheduled: round-robin across the chains, so K independent loads
     * are in flight at once. A node's load still depends on the
     * previous node of the SAME chain, which the scheduler respects. */
    OpList sched = {0};
    int32_t *prev_op = (int32_t *)malloc(nchains * sizeof(int32_t));
    if (!prev_op) {
        free(naive.ops);
        amms_workload_free(w);
        return NULL;
    }
    for (size_t c = 0; c < nchains; c++) {
        prev_op[c] = -1;
    }
    for (size_t s = 0; s < nnodes; s++) {
        for (size_t c = 0; c < nchains; c++) {
            size_t gi = c * nnodes + (size_t)w->ch_order[c][s];
            int32_t this_op = (int32_t)sched.n;
            if (!oplist_push(
                    &sched,
                    op_load((uint64_t)(uintptr_t)&w->ch_nodes[gi],
                            prev_op[c]))) {
                free(prev_op);
                free(naive.ops);
                free(sched.ops);
                amms_workload_free(w);
                return NULL;
            }
            if (!oplist_push(&sched, op_compute(8))) {
                free(prev_op);
                free(naive.ops);
                free(sched.ops);
                amms_workload_free(w);
                return NULL;
            }
            prev_op[c] = this_op;
        }
    }
    free(prev_op);
    w->ops_naive = naive.ops;
    w->n_naive = naive.n;
    w->ops_sched = sched.ops;
    w->n_sched = sched.n;
    return w;
}

/* ------------------------------------------------------------------ */
/* DENSE: small cache-resident matvec, repeated (control case)         */
/* ------------------------------------------------------------------ */

AmmsWorkload *amms_workload_dense(size_t dim, size_t iters, uint64_t seed) {
    AmmsWorkload *w = workload_new(AMMS_WL_DENSE, "dense-resident");
    if (!w) {
        return NULL;
    }
    w->d_dim = dim;
    w->d_iters = iters;
    w->d_a = (int64_t *)malloc(dim * dim * sizeof(int64_t));
    w->d_x = (int64_t *)malloc(dim * sizeof(int64_t));
    w->d_y = (int64_t *)malloc(dim * sizeof(int64_t));
    if (!w->d_a || !w->d_x || !w->d_y) {
        amms_workload_free(w);
        return NULL;
    }
    AmmsPrng prng;
    amms_prng_seed(&prng, seed);
    for (size_t i = 0; i < dim * dim; i++) {
        w->d_a[i] = amms_prng_range(&prng, 1, 9);
    }
    for (size_t i = 0; i < dim; i++) {
        w->d_x[i] = amms_prng_range(&prng, -9, 9);
    }
    OpList list = {0};
    for (size_t it = 0; it < iters; it++) {
        for (size_t r = 0; r < dim; r++) {
            for (size_t c = 0; c < dim; c++) {
                if (!oplist_push(
                        &list,
                        op_load((uint64_t)(uintptr_t)&w->d_a[r * dim + c],
                                -1))) {
                    free(list.ops);
                    amms_workload_free(w);
                    return NULL;
                }
                if (!oplist_push(
                        &list,
                        op_load((uint64_t)(uintptr_t)&w->d_x[c], -1))) {
                    free(list.ops);
                    amms_workload_free(w);
                    return NULL;
                }
                if (!oplist_push(&list, op_compute(2))) {
                    free(list.ops);
                    amms_workload_free(w);
                    return NULL;
                }
            }
        }
    }
    w->ops_naive = list.ops;
    w->n_naive = list.n;
    w->ops_sched = (AmmsOp *)malloc(list.n * sizeof(AmmsOp));
    if (!w->ops_sched) {
        amms_workload_free(w);
        return NULL;
    }
    memcpy(w->ops_sched, list.ops, list.n * sizeof(AmmsOp));
    w->n_sched = list.n;
    return w;
}

/* ------------------------------------------------------------------ */
/* Verification runs: real computation, both orders                    */
/* ------------------------------------------------------------------ */

int amms_workload_run(AmmsWorkload *w, int scheduled, int64_t *out,
                      size_t *out_len) {
    if (!w || !out || !out_len) {
        return -1;
    }
    switch (w->kind) {
    case AMMS_WL_SPMV: {
        /* Tile order is the same row order here (tiles are consecutive
         * row ranges), so both orders compute identically; run it
         * anyway so the check is real. */
        for (size_t r = 0; r < w->sp_rows; r++) {
            int64_t acc = 0;
            for (size_t k = w->sp_row_ptr[r]; k < w->sp_row_ptr[r + 1]; k++) {
                acc += w->sp_val[k] * w->sp_x[w->sp_col[k]];
            }
            out[r] = acc;
        }
        *out_len = w->sp_rows;
        return 0;
    }
    case AMMS_WL_GATHER: {
        for (size_t i = 0; i < w->g_n; i++) {
            out[i] = w->g_x[w->g_idx[i]];
        }
        *out_len = w->g_n;
        return 0;
    }
    case AMMS_WL_CHAINS: {
        int64_t sum = 0;
        if (scheduled) {
            for (size_t s = 0; s < w->ch_nnodes; s++) {
                for (size_t c = 0; c < w->ch_nchains; c++) {
                    size_t gi = c * w->ch_nnodes + (size_t)w->ch_order[c][s];
                    sum += w->ch_nodes[gi].val;
                }
            }
        } else {
            for (size_t c = 0; c < w->ch_nchains; c++) {
                for (size_t s = 0; s < w->ch_nnodes; s++) {
                    size_t gi = c * w->ch_nnodes + (size_t)w->ch_order[c][s];
                    sum += w->ch_nodes[gi].val;
                }
            }
        }
        out[0] = sum;
        *out_len = 1;
        return 0;
    }
    case AMMS_WL_DENSE: {
        for (size_t it = 0; it < w->d_iters; it++) {
            for (size_t r = 0; r < w->d_dim; r++) {
                int64_t acc = 0;
                for (size_t c = 0; c < w->d_dim; c++) {
                    acc += w->d_a[r * w->d_dim + c] * w->d_x[c];
                }
                out[r] = acc;
            }
        }
        *out_len = w->d_dim;
        return 0;
    }
    }
    return -1;
}
