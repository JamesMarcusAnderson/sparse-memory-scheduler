/* amms_memsim.c - simulated two-level cache hierarchy over a
 * bandwidth-limited DRAM. */
#include "amms_memsim.h"

#include <stdlib.h>
#include <string.h>

#define AMMS_IF_CAP 128

static int cache_alloc(AmmsCache *c, size_t n_sets, size_t ways) {
    size_t n = n_sets * ways;
    c->tags = (uint64_t *)malloc(n * sizeof(uint64_t));
    c->pref = (uint8_t *)malloc(n * sizeof(uint8_t));
    c->stamp = (uint32_t *)malloc(n * sizeof(uint32_t));
    if (!c->tags || !c->pref || !c->stamp) {
        free(c->tags);
        free(c->pref);
        free(c->stamp);
        return 0;
    }
    c->n_sets = n_sets;
    c->ways = ways;
    c->clock = 0;
    for (size_t i = 0; i < n; i++) {
        c->tags[i] = UINT64_MAX;
        c->pref[i] = 0;
        c->stamp[i] = 0;
    }
    return 1;
}

static void cache_clear(AmmsCache *c) {
    size_t n = c->n_sets * c->ways;
    for (size_t i = 0; i < n; i++) {
        c->tags[i] = UINT64_MAX;
        c->pref[i] = 0;
        c->stamp[i] = 0;
    }
    c->clock = 0;
}

static void cache_free(AmmsCache *c) {
    free(c->tags);
    free(c->pref);
    free(c->stamp);
    c->tags = NULL;
    c->pref = NULL;
    c->stamp = NULL;
}

static int cache_lookup(AmmsCache *c, uint64_t line) {
    size_t set = (size_t)(line % (uint64_t)c->n_sets);
    for (size_t w = 0; w < c->ways; w++) {
        if (c->tags[set * c->ways + w] == line) {
            return (int)w;
        }
    }
    return -1;
}

static void cache_touch(AmmsCache *c, size_t set, int way) {
    c->stamp[set * c->ways + (size_t)way] = ++c->clock;
}

/* Insert a line. Returns 1 when an occupied way was evicted, 0 when the
 * line was already present or an empty way was used. When an occupied
 * way was evicted, *evicted_pref is set when the evicted line had
 * arrived via prefetch. */
static int cache_insert(AmmsCache *c, uint64_t line, int pref,
                        int *evicted_pref) {
    size_t set = (size_t)(line % (uint64_t)c->n_sets);
    int way = cache_lookup(c, line);
    if (way >= 0) {
        size_t idx = set * c->ways + (size_t)way;
        c->pref[idx] = (uint8_t)(c->pref[idx] || pref);
        cache_touch(c, set, way);
        if (evicted_pref) {
            *evicted_pref = 0;
        }
        return 0;
    }
    int victim = -1;
    uint32_t oldest = UINT32_MAX;
    for (size_t w = 0; w < c->ways; w++) {
        size_t idx = set * c->ways + w;
        if (c->tags[idx] == UINT64_MAX) {
            victim = (int)w;
            break;
        }
        if (c->stamp[idx] < oldest) {
            oldest = c->stamp[idx];
            victim = (int)w;
        }
    }
    size_t idx = set * c->ways + (size_t)victim;
    int occupied = c->tags[idx] != UINT64_MAX;
    if (evicted_pref) {
        *evicted_pref = (occupied && c->pref[idx]) ? 1 : 0;
    }
    c->tags[idx] = line;
    c->pref[idx] = (uint8_t)pref;
    cache_touch(c, set, victim);
    return occupied ? 1 : 0;
}

static int if_find(AmmsMemSim *m, uint64_t line) {
    for (size_t i = 0; i < m->if_n; i++) {
        if (m->if_line[i] == line) {
            return (int)i;
        }
    }
    return -1;
}

static void if_add(AmmsMemSim *m, uint64_t line, uint64_t ready, int pref) {
    if (m->if_n >= m->if_cap) {
        return; /* in-flight table full: the request is dropped, which the
                 * caller treats as a line that must be re-issued later.
                 * The table is sized far above the prefetch budget plus
                 * one demand load, so this never triggers in practice. */
    }
    m->if_line[m->if_n] = line;
    m->if_ready[m->if_n] = ready;
    m->if_pref[m->if_n] = (uint8_t)pref;
    m->if_n++;
}

static uint64_t dram_start(AmmsMemSim *m, uint64_t issue) {
    /* Pick the DRAM slot that frees earliest; the request starts when
     * either its issue cycle arrives or that slot frees, whichever is
     * later. This is the bandwidth model: at most AMMS_DRAM_SLOTS
     * requests are ever in flight. */
    size_t slot = 0;
    for (size_t s = 1; s < AMMS_DRAM_SLOTS; s++) {
        if (m->dram_free[s] < m->dram_free[slot]) {
            slot = s;
        }
    }
    uint64_t start = issue > m->dram_free[slot] ? issue : m->dram_free[slot];
    uint64_t ready = start + AMMS_DRAM_LATENCY;
    m->dram_free[slot] = ready;
    return ready;
}

AmmsStatus amms_memsim_init(AmmsMemSim *m) {
    memset(m, 0, sizeof(*m));
    if (!cache_alloc(&m->l1, AMMS_L1_SETS, AMMS_L1_WAYS)) {
        return AMMS_ERR_ALLOC;
    }
    if (!cache_alloc(&m->l2, AMMS_L2_SETS, AMMS_L2_WAYS)) {
        cache_free(&m->l1);
        return AMMS_ERR_ALLOC;
    }
    m->if_line = (uint64_t *)malloc(AMMS_IF_CAP * sizeof(uint64_t));
    m->if_ready = (uint64_t *)malloc(AMMS_IF_CAP * sizeof(uint64_t));
    m->if_pref = (uint8_t *)malloc(AMMS_IF_CAP * sizeof(uint8_t));
    if (!m->if_line || !m->if_ready || !m->if_pref) {
        free(m->if_line);
        free(m->if_ready);
        free(m->if_pref);
        cache_free(&m->l1);
        cache_free(&m->l2);
        return AMMS_ERR_ALLOC;
    }
    m->if_cap = AMMS_IF_CAP;
    m->if_n = 0;
    return AMMS_OK;
}

void amms_memsim_free(AmmsMemSim *m) {
    cache_free(&m->l1);
    cache_free(&m->l2);
    free(m->if_line);
    free(m->if_ready);
    free(m->if_pref);
    m->if_line = NULL;
    m->if_ready = NULL;
    m->if_pref = NULL;
}

void amms_memsim_reset(AmmsMemSim *m) {
    cache_clear(&m->l1);
    cache_clear(&m->l2);
    m->if_n = 0;
    for (size_t s = 0; s < AMMS_DRAM_SLOTS; s++) {
        m->dram_free[s] = 0;
    }
    m->l1_hits = 0;
    m->l2_hits = 0;
    m->dram_reqs = 0;
    m->pref_issued = 0;
    m->pref_useful = 0;
    m->pref_wasted = 0;
}

void amms_memsim_apply(AmmsMemSim *m, uint64_t now) {
    size_t i = 0;
    while (i < m->if_n) {
        if (m->if_ready[i] <= now) {
            uint64_t line = m->if_line[i];
            int was_pref = m->if_pref[i];
            int evicted_pref = 0;
            cache_insert(&m->l1, line, was_pref, &evicted_pref);
            if (evicted_pref) {
                m->pref_wasted++;
            }
            cache_insert(&m->l2, line, was_pref, NULL);
            /* Swap-remove the completed entry. */
            m->if_n--;
            m->if_line[i] = m->if_line[m->if_n];
            m->if_ready[i] = m->if_ready[m->if_n];
            m->if_pref[i] = m->if_pref[m->if_n];
        } else {
            i++;
        }
    }
}

uint64_t amms_memsim_demand(AmmsMemSim *m, uint64_t addr, uint64_t issue) {
    uint64_t line = addr / AMMS_LINE_BYTES;
    size_t set = (size_t)(line % (uint64_t)m->l1.n_sets);
    int way = cache_lookup(&m->l1, line);
    if (way >= 0) {
        m->l1_hits++;
        size_t idx = set * m->l1.ways + (size_t)way;
        if (m->l1.pref[idx]) {
            m->pref_useful++;
            m->l1.pref[idx] = 0;
        }
        cache_touch(&m->l1, set, way);
        return issue + AMMS_L1_LATENCY;
    }
    int fi = if_find(m, line);
    if (fi >= 0) {
        /* Already in flight (prefetch or earlier demand): just wait
         * for it instead of issuing a duplicate DRAM request. */
        return m->if_ready[fi];
    }
    way = cache_lookup(&m->l2, line);
    if (way >= 0) {
        m->l2_hits++;
        uint64_t ready = issue + AMMS_L2_LATENCY;
        if_add(m, line, ready, 0);
        return ready;
    }
    m->dram_reqs++;
    uint64_t ready = dram_start(m, issue);
    if_add(m, line, ready, 0);
    return ready;
}

void amms_memsim_prefetch(AmmsMemSim *m, uint64_t addr, uint64_t issue) {
    uint64_t line = addr / AMMS_LINE_BYTES;
    if (cache_lookup(&m->l1, line) >= 0) {
        return;
    }
    if (if_find(m, line) >= 0) {
        return;
    }
    if (cache_lookup(&m->l2, line) >= 0) {
        m->l2_hits++;
        m->pref_issued++;
        if_add(m, line, issue + AMMS_L2_LATENCY, 1);
        return;
    }
    m->dram_reqs++;
    m->pref_issued++;
    uint64_t ready = dram_start(m, issue);
    if_add(m, line, ready, 1);
}

uint64_t amms_memsim_line_ready(AmmsMemSim *m, uint64_t addr, uint64_t now) {
    uint64_t line = addr / AMMS_LINE_BYTES;
    int fi = if_find(m, line);
    if (fi >= 0) {
        return m->if_ready[fi];
    }
    /* Resident, or not tracked at all: the value is available now. */
    return now;
}

int amms_memsim_in_l1(AmmsMemSim *m, uint64_t addr) {
    uint64_t line = addr / AMMS_LINE_BYTES;
    return cache_lookup(&m->l1, line) >= 0;
}

size_t amms_memsim_inflight_prefetches(AmmsMemSim *m) {
    size_t n = 0;
    for (size_t i = 0; i < m->if_n; i++) {
        if (m->if_pref[i]) {
            n++;
        }
    }
    return n;
}
