/* main.c - AMMS benchmark driver.
 *
 * Builds the four sparse workloads and runs the head-to-head harness.
 * Usage: ./amms [small] - "small" runs the reduced sizes used by the
 * test suite; the default runs the full benchmark sizes.
 *
 * Every number printed is measured by the simulated memory hierarchy
 * in amms_memsim.c (32 KiB L1, 256 KiB L2, 220-cycle DRAM, 32
 * concurrent DRAM requests). They describe scheduling quality inside
 * this model, not the performance of any real chip.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "amms_bench.h"
#include "amms_workload.h"

int main(int argc, char **argv) {
    int small = argc > 1 && strcmp(argv[1], "small") == 0;

    printf("AMMS - AutistAudit Memory Scheduler\n");
    printf("Model: L1 32 KiB / 4cyc, L2 256 KiB / 14cyc, DRAM 220cyc, "
           "32 slots\n");
    printf("Scheduler: dependency-aware prefetch (220-cycle runway, "
           "24 in flight), tile working-set prefetch, multi-chain "
           "pointer-chase lookahead\n\n");

    AmmsWorkload *spmv =
        small ? amms_workload_spmv(1024, 4096, 8, 256, 0xA11CE)
              : amms_workload_spmv(8192, 32768, 8, 256, 0xA11CE);
    AmmsWorkload *gather =
        small ? amms_workload_gather(8192, 1 << 20, 0x6A7E5)
              : amms_workload_gather(65536, 1 << 20, 0x6A7E5);
    AmmsWorkload *chains =
        small ? amms_workload_chains(8, 1024, 0xC4A1)
              : amms_workload_chains(24, 8192, 0xC4A1);
    AmmsWorkload *dense =
        small ? amms_workload_dense(32, 200, 0xDE55)
              : amms_workload_dense(64, 400, 0xDE55);

    if (!spmv || !gather || !chains || !dense) {
        fprintf(stderr, "amms: workload allocation failed\n");
        amms_workload_free(spmv);
        amms_workload_free(gather);
        amms_workload_free(chains);
        amms_workload_free(dense);
        return 1;
    }

    /* Report the measured tile working-set size: this is what the
     * scheduler keeps cache-resident. */
    {
        size_t total_lines = 0;
        for (size_t t = 0; t < spmv->n_tiles; t++) {
            total_lines += spmv->tiles[t].n_lines;
        }
        printf("spmv tiles: %zu, mean working set %.1f lines (%.1f KiB)\n\n",
               spmv->n_tiles,
               (double)total_lines / (double)spmv->n_tiles,
               (double)total_lines / (double)spmv->n_tiles *
                   AMMS_LINE_BYTES / 1024.0);
    }

    amms_bench_print_header();
    AmmsBenchResult r;

    r = amms_bench_run(spmv);
    amms_bench_print(&r);
    r = amms_bench_run(gather);
    amms_bench_print(&r);
    r = amms_bench_run(chains);
    amms_bench_print(&r);
    r = amms_bench_run(dense);
    amms_bench_print(&r);

    printf("\nCorrectness: scheduled execution must be bit-identical to "
           "naive on every workload (integer arithmetic throughout).\n");
    printf("Dense-resident is the control: scheduling must show parity, "
           "not a fake gain.\n");

    amms_workload_free(spmv);
    amms_workload_free(gather);
    amms_workload_free(chains);
    amms_workload_free(dense);
    return 0;
}
