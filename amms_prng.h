/* amms_prng.h - deterministic pseudo-random generator (xorshift64star).
 *
 * Written from scratch. Fixed seeds make every benchmark reproducible:
 * the same workload generator call always builds the same workload.
 */
#ifndef AMMS_PRNG_H
#define AMMS_PRNG_H

#include <stdint.h>

typedef struct {
    uint64_t state;
} AmmsPrng;

void amms_prng_seed(AmmsPrng *p, uint64_t seed);
uint64_t amms_prng_next(AmmsPrng *p);
/* Uniform integer in [0, bound). bound must be > 0. */
uint64_t amms_prng_below(AmmsPrng *p, uint64_t bound);
/* Uniform integer in [lo, hi]. */
int64_t amms_prng_range(AmmsPrng *p, int64_t lo, int64_t hi);

#endif /* AMMS_PRNG_H */
