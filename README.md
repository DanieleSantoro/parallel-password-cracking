# Parallel Password Cracking (OpenMP)

Mid-term project — Parallel Programming, M.Sc. Artificial Intelligence @ University of Florence.

Password recovery parallelized with OpenMP, in two attack modes:
**brute-force** over a reduced keyspace, and a **dictionary attack** over the real
RockYou wordlist. Passwords are hashed with Unix `crypt(3)` DES (deliberately slow
— the classic "slowed-down search problem"). The project is built incrementally,
one self-contained stage per file, from a single hash to the full optimized
parallel search.

## Problem

Given a list of `crypt(3)` DES hashes (known salt), recover the plaintext
passwords. The full 8-character keyspace over `[a-zA-Z0-9./]` is `64^8 ≈ 2.8e14`
— infeasible. Two reductions are used: **brute-force** (fix a known prefix,
brute-force the unknown suffix, `64^L`) and **dictionary** (only test real, common
passwords from a wordlist).

## Stages (`src/`)

| File | Stage | Concept |
|------|-------|---------|
| `pswToHash.cpp`          | 1   | Hash one password with `crypt_r` (DES, known salt) |
| `candidatesGen.cpp`      | 2   | Generate candidates from the reduced keyspace (index → string, base-64) |
| `sequentialPswCrack.cpp` | 3   | Sequential exhaustive search (reference baseline) |
| `parallelPswCrack.cpp`   | 4   | OpenMP parallel search (per-thread `crypt_r`, reduction, critical) |
| `validation.cpp`         | 5   | Validate parallel output == sequential (checksum) |
| `vectorizedCrack.cpp`    | 7   | Integer-packed hashes + `omp simd` compare, SoA layout |
| `layoutBenchmark.cpp`    | 7   | Memory layout study: SoA vs AoS |
| `dictCrack.cpp`          | 7   | Dictionary attack over the real RockYou wordlist |
| `benchmark.cpp`          | 6/7 | All-in-one benchmark (all experiments, CSV output) |

## Build

    g++ -O3 -fopenmp -march=native -std=c++17 <file>.cpp -lcrypt -o <file>

For the no-vectorization variant add `-DNO_SIMD`. `crypt_r` is a glibc extension —
build on Linux.

## Reproduce the full experiment matrix

    cd src
    curl -L -o rockyou.txt https://github.com/brannondorsey/naive-hashcat/releases/download/data/rockyou.txt
    chmod +x run_all.sh
    ./run_all.sh                 # -> results.csv (~20-30 min)
    python3 plot.py results.csv --cores <physical_cores>

`run_all.sh` measures strong scaling at two input sizes, three scheduling
policies, SoA vs AoS, SIMD on/off, and the dictionary attack. `plot.py` turns
`results.csv` into the report figures.

## Results (AMD Ryzen 5 2400G, 4 cores / 8 threads, Fedora 45, GCC 16.2.1)

Brute-force `64^4` (16,777,216 candidates), SoA, static, SIMD:

| Threads | Mean [s] | Speedup | Efficiency |
|--------:|---------:|--------:|-----------:|
| 1  | 74.85 | 1.00 | 100.0% |
| 2  | 39.44 | 1.90 | 94.9%  |
| 4  | 19.95 | 3.75 | 93.8%  |
| 8  | 12.09 | 6.19 | 77.4%  |
| 16 | 11.98 | 6.25 | 39.0%  |

- Near-ideal scaling through the 4 physical cores (94%); plateau at ~6.2× from 8
  threads (SMT contention + turbo throttling). Amdahl serial fraction `f ≈ 0.02`.
- Correctness: parallel output bit-identical to sequential at every configuration
  (checksum), plus a 100-run stress test with zero failures.
- Scheduling, SoA vs AoS and SIMD on/off are statistically indistinguishable —
  `crypt_r` dominates ~99% of runtime, so the comparison tail is not the bottleneck.
- Dictionary attack on real RockYou (14.3M entries): all targets recovered in
  ~10 s on 8 threads.

See `docs/Elaborato.pdf` for the full technical report and
`docs/Presentazione.pptx` for the slides.

## Key design points

- **`crypt_r`, not `crypt`**: plain `crypt()` uses a shared internal buffer and is
  not thread-safe. Each thread gets its own `crypt_data` buffer — the single most
  important correctness requirement.
- **`reduction`** for the match counter avoids a shared counter and false sharing.
- **`schedule(static)`** is optimal on this uniform workload.
- **SoA + `omp simd`** for a vectorized, branchless compare.
- **One parallel kernel, two attack modes**: brute-force and dictionary share the
  same OpenMP structure — only the candidate source differs.

## Author

Daniele Santoro — github.com/DanieleSantoro
