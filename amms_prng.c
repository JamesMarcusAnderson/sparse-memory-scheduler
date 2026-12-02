/* amms_prng.c - deterministic xorshift64star generator. */
#include "amms_prng.h"

void amms_prng_seed(AmmsPrng *p, uint64_t seed) {
    /* Zero is a fixed point for xorshift; never let the state be zero. */
    p->state = seed ? seed : 0x9E3779B97F4A7C15ULL;
}

uint64_t amms_prng_next(AmmsPrng *p) {
    uint64_t x = p->state;
    x ^= x >> 12;
    x ^= x << 25;
    x ^= x >> 27;
    p->state = x;
    return x * 0x2545F4914F6CDD1DULL;
}

uint64_t amms_prng_below(AmmsPrng *p, uint64_t bound) {
    /* Rejection sampling: no modulo bias. */
    uint64_t limit = UINT64_MAX - (UINT64_MAX % bound);
    uint64_t r;
    do {
        r = amms_prng_next(p);
    } while (r >= limit);
    return r % bound;
}

int64_t amms_prng_range(AmmsPrng *p, int64_t lo, int64_t hi) {
    if (hi <= lo) {
        return lo;
    }
    return lo + (int64_t)amms_prng_below(p, (uint64_t)(hi - lo + 1));
}
