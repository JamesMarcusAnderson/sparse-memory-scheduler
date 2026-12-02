# AMMS — AutistAudit Memory Scheduler

Zero-overhead, hardware-aware memory scheduling for sparse and
irregular workloads, written from scratch in pure C11. No third-party
code, no GPU, no vendor lock-in: the scheduler is measured against a
simulated memory hierarchy on this machine, so its decisions are
quantified without any hardware in the loop.

## The problem

Raw compute scales faster than memory bandwidth. Sparse and irregular
workloads — sparse matrix-vector multiply, irregular gathers, pointer
chasing over graphs and linked structures — spend most of their time
waiting on memory, because each access is a data-dependent miss that
no static schedule can see coming. The scheduler's job is to hide
that latency: reorder work, prefetch ahead, and keep working sets
cache-resident, without changing the results.

Note on a number this project does NOT use: the briefing that
motivated this build claimed clusters sit idle at 20–40% utilization
waiting on memory. That figure is unverified — it arrived with
citations to sources that were never supplied — so it is not cited
anywhere in this project. The utilization numbers below are measured
by this project's own simulator, and the README says exactly how.

## How it works

### The model (`amms_memsim.c`)

A two-level set-associative LRU cache hierarchy over a
bandwidth-limited DRAM:

- L1: 32 KiB, 4-way, 64-byte lines, 4-cycle hit
- L2: 256 KiB, 8-way, 64-byte lines, 14-cycle hit
- DRAM: 220-cycle latency, at most 32 concurrent requests

The 32-request limit is the bandwidth model: at most 32 fetches can
be in flight, so a burst of prefetches queues like real DRAM traffic.
Lines are inserted into the caches only when their ready cycle
arrives, so a prefetch issued early cannot be "used" before the data
would really be there. Prefetches are tracked separately from demand
loads: a line inserted by a prefetch is flagged, a demand hit on a
flagged line counts as useful, and evicting a flagged line before any
demand hit counts as wasted. Those counters are printed, so a
scheduler that prefetches garbage is visible.

### The scheduler (`amms_scheduler.c`)

Two engines run the same op trace. The naive engine issues each load
only when the worker reaches it, so every DRAM miss stalls the worker
for the full latency. The scheduled engine adds three mechanisms:

1. **Dependency-aware prefetch.** A prefetch cursor runs ahead of the
   worker, issuing loads for upcoming ops up to one DRAM latency of
   compute runway ahead, capped at 24 prefetches in flight. A load
   whose address depends on an earlier load (an index value, a
   pointer) is not issued until that earlier load has delivered its
   value. The cursor never uses future knowledge it could not have.
2. **Tile working-set prefetch.** The SpMV trace carries tile markers;
   at each marker the scheduler prefetches the tile's whole working
   set (mean 10.0 KiB per tile in the benchmark) so the working set is
   cache-resident when the worker gets there.
3. **Pointer-chase lookahead.** The chain trace is interleaved
   round-robin across 24 independent chains, so 24 loads are in flight
   at once. A node's load still depends on the previous node of the
   same chain, which the scheduler respects — the overlap comes from
   independence between chains, not from peeking at future pointers.

### The workloads (`amms_workload.c`)

- **spmv-clustered-csr** — 8192×32768 CSR matrix, 8 non-zeros per
  row, columns clustered near a slowly drifting center (like a real
  mesh matrix), 32 tiles of 256 rows.
- **gather-irregular** — `y[i] = x[idx[i]]`, 65,536 elements over a
  1M-element vector (8 MiB, far larger than the caches).
- **pointer-chase** — 24 linked lists × 8192 nodes, one cache line
  per node, traversal order shuffled inside each chain, 12 MiB total.
- **dense-resident** — 64×64 dense matvec, 400 iterations, working
  set fits in L1. The control case: scheduling must show parity here,
  not a fake gain.

All arithmetic is integer, so scheduled execution must produce
bit-identical results to naive execution on every workload. The
harness checks that with a real verification run in both orders.

## Build and run

```
make          # builds ./amms
make run      # runs the full benchmark
make small    # reduced sizes, for a quick run
make test     # builds and runs the test suite
make clean
```

Requires only a C11 compiler. No dependencies, no GPU, no network.

## Measured results

`./amms`, full sizes. All numbers are simulated cycles from the
model above — they measure scheduling quality inside this model, not
the performance of any real chip.

| workload | naive cycles | sched cycles | speedup | naive util | sched util | stall cut | correct |
|---|---|---|---|---|---|---|---|
| spmv-clustered-csr | 4,457,096 | 917,936 | 4.86x | 2.9% | 14.3% | 81.8% | yes |
| gather-irregular | 15,302,354 | 901,592 | 16.97x | 0.9% | 14.5% | 94.9% | yes |
| pointer-chase | 44,826,624 | 2,359,512 | 19.00x | 3.5% | 66.7% | 98.2% | yes |
| dense-resident | 16,640,176 | 16,384,216 | 1.02x | 19.7% | 20.0% | 1.9% | yes |

Prefetch accounting (scheduled runs): SpMV issued 16,386 prefetches,
16,386 useful, 0 wasted. Gather issued 69,374, 65,292 useful, 4,053
wasted (5.8% — the prefetch distance sometimes overshoots on the
random index stream, and the harness reports it rather than hiding
it). Pointer-chase issued 196,608, 196,607 useful, 1 wasted. Dense
issued 14,885, all useful, 0 wasted — the small residual gain there
is warmup prefetching of the sequential stream, which is a real
streaming gain, not a sparse-scheduling gain; in steady state the
dense control is at parity (1.02x over 400 iterations).

Why the sparse speedups are large: the naive engine is fully
serialized on 220-cycle misses — one load in flight at a time — while
the scheduled engine keeps up to 24 loads in flight. That is genuine
memory-level parallelism, the same effect that makes GPUs fast on
irregular work. The numbers are bounded by the model's bandwidth
(32 concurrent DRAM requests), not by anything the scheduler
pretends about hardware.

## Tests

`make test` — 34 checks, 0 failures. The suite proves:

- (a) **correctness** — scheduled execution is bit-identical to naive
  on every benchmark;
- (b) **measured improvement** — stall cycles and utilization improve
  on the sparse workloads (numbers printed by the tests);
- (c) **no fake gains** — the dense cache-resident control shows
  parity (scheduled within 2% of naive in steady state) and is never
  slower;
- (d) **simulator sanity** — a cold miss costs exactly the DRAM
  latency, an L1 hit costs exactly the L1 latency, prefetches are
  counted useful, and the same workload run twice gives identical
  cycle counts.

## Honest limits

- **It is a simulator, not hardware.** Latencies, cache sizes, and
  the 32-request bandwidth cap are chosen parameters, not measurements
  of a real chip. The speedups describe scheduling quality inside
  this model. Porting the scheduler to a real GPU or accelerator
  needs the same mechanisms re-measured against that hardware's
  actual latencies and bandwidth.
- **The simulator does not model** write-back traffic, cache
  coherence between cores, TLB misses, bank conflicts, refresh, or
  power. It is a single-worker, read-mostly model: every workload
  here is dominated by loads.
- **The prefetch cursor reads addresses from the static trace.**
  For SpMV and gather that is legitimate — the CSR structure and the
  index stream are known to the program before the loop runs, and the
  dependency rule forces the cursor to wait for index values. For a
  workload whose future addresses genuinely cannot be computed
  ahead of time, only the multi-chain interleaving applies.
- **The dense control's residual 1.02x** is warmup prefetching, not
  sparse scheduling. It is reported, not claimed as a scheduling win.
- **Tile working sets are computed from the CSR structure in
  advance.** That is legitimate for a static sparse matrix (the
  structure is known before the multiply runs) but would need an
  online pass for a matrix whose structure changes at runtime.
- **No floating point in the workloads.** Integer arithmetic is what
  makes the bit-exact correctness check possible; a floating-point
  variant would need an epsilon-based equivalence check instead.

## Files

| file | lines | what |
|---|---|---|
| `amms_types.h` | 43 | model constants |
| `amms_prng.h` / `amms_prng.c` | 22 / 33 | deterministic xorshift64star |
| `amms_memsim.h` / `amms_memsim.c` | 58 / 295 | cache hierarchy + DRAM model |
| `amms_workload.h` / `amms_workload.c` | 106 / 592 | workload generators + verification |
| `amms_scheduler.h` / `amms_scheduler.c` | 43 / 169 | naive + scheduled engines |
| `amms_bench.h` / `amms_bench.c` | 27 / 77 | head-to-head harness |
| `main.c` | 87 | benchmark driver |
| `tests/test_amms.c` | 211 | test suite (34 checks) |
| `Makefile` | 27 | build |
| total | 1,784 | |

Local build only. Nothing here has been pushed anywhere.
