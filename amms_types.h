/* amms_types.h - shared constants and types for the AMMS scheduler.
 *
 * AMMS = AutistAudit Memory Scheduler. All code here is written from
 * scratch for this project. The simulated hardware below is a documented
 * MODEL used to measure scheduling quality; its parameters are chosen to
 * represent a latency-bound random-access regime, not a claim about any
 * real chip. All benchmark numbers the harness prints come from this
 * model, and the README says so.
 */
#ifndef AMMS_TYPES_H
#define AMMS_TYPES_H

#include <stdint.h>
#include <stddef.h>

/* Simulated memory hierarchy parameters (cycles). */
#define AMMS_LINE_BYTES 64        /* cache line size */
#define AMMS_L1_SETS 128          /* 128 sets x 4 ways x 64 B = 32 KiB L1 */
#define AMMS_L1_WAYS 4
#define AMMS_L2_SETS 512          /* 512 sets x 8 ways x 64 B = 256 KiB L2 */
#define AMMS_L2_WAYS 8
#define AMMS_L1_LATENCY 4         /* cycles to serve an L1 hit */
#define AMMS_L2_LATENCY 14        /* cycles to serve an L2 hit */
#define AMMS_DRAM_LATENCY 220     /* cycles for a DRAM fetch once started */
#define AMMS_DRAM_SLOTS 32        /* max concurrent DRAM requests (bandwidth) */

/* Scheduler parameters. */
#define AMMS_PREFETCH_BUDGET 24   /* max in-flight prefetches at once */
#define AMMS_PREFETCH_RUNWAY 220  /* prefetch that many compute cycles ahead */

typedef enum {
    AMMS_OK = 0,
    AMMS_ERR_ALLOC = 1,
    AMMS_ERR_ARG = 2
} AmmsStatus;

#endif /* AMMS_TYPES_H */
