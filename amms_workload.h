/* amms_workload.h - sparse workload model and benchmark generator.
 *
 * A workload is a trace of micro-operations (loads with explicit
 * dependencies, compute steps, tile markers) plus the real data the
 * trace refers to. The scheduler works on the trace; a separate
 * verification run executes the real computation in naive order and in
 * scheduled order and compares the results bit for bit, which is what
 * makes the reordering honest: integer arithmetic everywhere, so any
 * order change that altered a result would be caught exactly.
 *
 * Workloads:
 *   SPMV    - sparse matrix-vector multiply on a clustered CSR matrix
 *             (columns cluster near a slowly moving center, like a real
 *             mesh matrix, so tiles have small working sets).
 *   GATHER  - y[i] = x[idx[i]] over a large irregular index stream.
 *   CHAINS  - pointer-chase traversal over several linked lists whose
 *             nodes are laid out in shuffled order (irregular access,
 *             each load depends on the previous node's pointer).
 *   DENSE   - small cache-resident dense matvec, repeated: the control
 *             case, where scheduling must show parity, not fake gains.
 */
#ifndef AMMS_WORKLOAD_H
#define AMMS_WORKLOAD_H

#include "amms_types.h"

typedef enum {
    AMMS_OP_LOAD,
    AMMS_OP_COMPUTE,
    AMMS_OP_TILE
} AmmsOpKind;

typedef struct {
    AmmsOpKind kind;
    uint64_t addr;    /* LOAD: byte address to load */
    int32_t depends;  /* LOAD: op index this load depends on, -1 = none */
    uint32_t cycles;  /* COMPUTE: cycles of work */
    int32_t tile;     /* TILE: tile index */
} AmmsOp;

typedef struct {
    uint64_t *lines;  /* cache-line addresses of the tile working set */
    size_t n_lines;
} AmmsTile;

typedef enum {
    AMMS_WL_SPMV,
    AMMS_WL_GATHER,
    AMMS_WL_CHAINS,
    AMMS_WL_DENSE
} AmmsWlKind;

/* One node of a pointer-chase chain. Exactly one cache line, so each
 * node visit costs one line fetch. */
typedef struct {
    int64_t val;
    int32_t next;      /* index of the next node in this chain, -1 = end */
    char pad[52];
} AmmsNode;

typedef struct AmmsWorkload {
    AmmsWlKind kind;
    const char *name;
    AmmsOp *ops_naive;
    size_t n_naive;
    AmmsOp *ops_sched;
    size_t n_sched;
    AmmsTile *tiles;
    size_t n_tiles;
    /* SPMV data (CSR). */
    size_t sp_rows, sp_cols, sp_nnz_per_row;
    size_t *sp_row_ptr;
    int32_t *sp_col;
    int64_t *sp_val;
    int64_t *sp_x;
    int64_t *sp_y;
    /* GATHER data. */
    size_t g_n, g_xn;
    int32_t *g_idx;
    int64_t *g_x;
    int64_t *g_y;
    /* CHAINS data. */
    size_t ch_nchains, ch_nnodes;
    AmmsNode *ch_nodes;
    int32_t **ch_order; /* traversal order per chain: node indices */
    int64_t ch_sum;
    /* DENSE data. */
    size_t d_dim, d_iters;
    int64_t *d_a, *d_x, *d_y;
} AmmsWorkload;

AmmsWorkload *amms_workload_spmv(size_t rows, size_t cols, size_t nnz_per_row,
                                 size_t tile_rows, uint64_t seed);
AmmsWorkload *amms_workload_gather(size_t n, size_t xn, uint64_t seed);
AmmsWorkload *amms_workload_chains(size_t nchains, size_t nnodes,
                                  uint64_t seed);
AmmsWorkload *amms_workload_dense(size_t dim, size_t iters, uint64_t seed);
void amms_workload_free(AmmsWorkload *w);

/* Execute the real computation in naive order (scheduled = 0) or in
 * scheduled order (scheduled = 1) into `out`. Returns 0 on success.
 * The caller compares the two outputs for exact equality. */
int amms_workload_run(AmmsWorkload *w, int scheduled, int64_t *out,
                      size_t *out_len);

#endif /* AMMS_WORKLOAD_H */
