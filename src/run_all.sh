#!/usr/bin/env bash
# =====================================================================
#  run_all.sh — run the FULL experiment matrix in one command.
#  Produces results.csv covering every rubric requirement:
#    1. Strong scaling, multiple input sizes (64^3 and 64^4)
#    2. Scheduling: static / dynamic,1024 / guided
#    3. Memory layout: SoA vs AoS
#    4. Vectorization: SIMD on vs off
#    5. Dictionary attack on a real wordlist (if rockyou.txt present)
#  Each row = mean/std/min/max over 5 runs (2 warm-up discarded).
#
#  Usage:  ./run_all.sh
#  Tip:    close heavy apps first; let it run undisturbed (~25-35 min).
# =====================================================================
set -euo pipefail
CXX="g++ -O3 -fopenmp -march=native -std=c++17"
OUT="results.csv"
TARGETS=8

echo ">> building..."
$CXX           benchmark.cpp -lcrypt -o benchmark
$CXX -DNO_SIMD benchmark.cpp -lcrypt -o benchmark_nosimd

# shared CSV header (strip per-run header with tail -n +2)
head -1 <(PWCRACK_CSV=1 ./benchmark brute 1 1 soa) > "$OUT"
emit(){ PWCRACK_CSV=1 "$@" | tail -n +2 >> "$OUT"; }

echo ">> [1/5] strong scaling, suffix 3 (64^3) ..."
OMP_SCHEDULE=static emit ./benchmark brute 3 $TARGETS soa
echo ">> [2/5] strong scaling, suffix 4 (64^4) — the headline curve ..."
OMP_SCHEDULE=static emit ./benchmark brute 4 $TARGETS soa

echo ">> [3/5] scheduling comparison (64^4) ..."
for s in static "dynamic,1024" guided; do
  echo "     schedule=$s"; OMP_SCHEDULE="$s" emit ./benchmark brute 4 $TARGETS soa
done

echo ">> [4/5] layout SoA vs AoS (64^4, static) ..."
OMP_SCHEDULE=static emit ./benchmark brute 4 $TARGETS soa
OMP_SCHEDULE=static emit ./benchmark brute 4 $TARGETS aos

echo ">> [5/5] vectorization on vs off (64^4, static) ..."
OMP_SCHEDULE=static emit ./benchmark        brute 4 $TARGETS soa
OMP_SCHEDULE=static emit ./benchmark_nosimd brute 4 $TARGETS soa

if [ -f rockyou.txt ]; then
  echo ">> [extra] dictionary attack on real RockYou ..."
  OMP_SCHEDULE=static emit ./benchmark dict rockyou.txt $TARGETS soa
else
  echo ">> (rockyou.txt not found — skipping dictionary run;"
  echo ">>  get it with: curl -L -o rockyou.txt https://github.com/brannondorsey/naive-hashcat/releases/download/data/rockyou.txt )"
fi

echo ">> done -> $OUT"
echo ">> now:  python3 plot.py --cores <your_physical_cores>"
