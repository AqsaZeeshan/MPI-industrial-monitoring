#!/usr/bin/env bash
#
# run.sh - one command for the whole experiment.
#
#   ./run.sh                          build, correctness check, strong + weak scaling
#                                     sweep, then regenerate results.csv and plots/
#   ./run.sh check                    build + correctness check only (for the live demo)
#   ./run.sh cluster cluster/hostfile multi-machine runs using a hostfile; the log is
#                                     saved in cluster/ and results.csv is regenerated
#
# Settings (override on the command line, e.g.  REPS=5 PROCS="1 2 4" ./run.sh):
#   REPS           runs per configuration; the median is reported      (default 3)
#   PROCS          process counts for the sweep                        (default "1 2 4 6 8 10 12 16")
#   CHECK_PROCS    process counts for the correctness check            (default "1 2 3 4 8 10")
#   STRONG_SIZE    fixed dataset size for strong scaling               (default 1000000)
#   WEAK_PER_PROC  rows per process for weak scaling                   (default 250000)
#   CLUSTER_PROCS  process counts for the multi-machine runs           (default "2 4 8")
#   MPIRUN_ARGS    extra mpirun options, e.g. "--mca btl_tcp_if_include en0"
#
# Timing method (as required by the brief): MPI_Wtime after an MPI_Barrier,
# median of REPS runs, computation + communication timed, file I/O reported
# separately. --oversubscribe is added ONLY when p exceeds the number of cores,
# and every such run is marked in outputs/raw_runs.csv.

set -euo pipefail
cd "$(dirname "$0")"

MODE="${1:-all}"
REPS="${REPS:-3}"
PROCS="${PROCS:-1 2 4 6 8 10 12 16}"
CHECK_PROCS="${CHECK_PROCS:-1 2 3 4 8 10}"
STRONG_SIZE="${STRONG_SIZE:-1000000}"
WEAK_PER_PROC="${WEAK_PER_PROC:-250000}"
CLUSTER_PROCS="${CLUSTER_PROCS:-2 4 8}"
MPIRUN_ARGS="${MPIRUN_ARGS:-}"
PYTHON="${PYTHON:-python3}"

K=3
# The real 10,000-row dataset uses the normal stopping rule.
REAL_ITER=300
REAL_TOL=1e-6
# Generated benchmark datasets run a FIXED number of iterations (tolerance 0),
# so every size and every p does the same amount of work per row. Without this,
# the weak-scaling comparison would mix different iteration counts.
BENCH_ITER=20
BENCH_TOL=0

CORES="$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 1)"
mkdir -p bin outputs/logs outputs/bench data/benchmark plots cluster

log() { printf '\n==> %s\n' "$*"; }

# ---------------------------------------------------------------- build
build() {
    if [ ! -f data/features.csv ]; then
        log "data/features.csv not found - running scripts/preprocess.py"
        "$PYTHON" scripts/preprocess.py
    fi
    log "Building bin/serial and bin/parallel"
    cc    -O2 -std=c99 -Wall -Wextra -o bin/serial   src/serial.c   -lm
    mpicc -O2 -std=c99 -Wall -Wextra -o bin/parallel src/parallel.c -lm
}

# --------------------------------------------------------------- helpers
# Value of key=... from a TIMING line.
field() { echo "$1" | tr ',' '\n' | grep "^$2=" | cut -d= -f2; }

oversub_flag() {
    if [ "$1" -gt "$CORES" ]; then echo "--oversubscribe"; fi
}

dataset_for() {   # size -> path of the CSV with that many rows
    if [ "$1" -eq 10000 ]; then
        echo "data/features.csv"
    else
        local f="data/benchmark/features_$1.csv"
        if [ ! -f "$f" ]; then
            "$PYTHON" scripts/generate_data.py data/features.csv "$1" "$f" >&2
        fi
        echo "$f"
    fi
}

params_for() {    # size -> "max_iter tolerance"
    if [ "$1" -eq 10000 ]; then echo "$REAL_ITER $REAL_TOL"; else echo "$BENCH_ITER $BENCH_TOL"; fi
}

RAW="outputs/raw_runs.csv"
RAW_HEADER="size,procs,machines,rep,program,time,comp_avg,comp_max,comm_avg,comm_max,iterations,check,oversubscribed"

run_serial() {    # size rep [rawfile]
    local size=$1 rep=$2 raw=${3:-$RAW} data iter tol out line
    data="$(dataset_for "$size")"; read -r iter tol <<<"$(params_for "$size")"
    out="$(./bin/serial "$data" $K "$iter" "$tol" "outputs/bench/serial_$size")"
    echo "$out" >> "outputs/logs/serial_$size.log"
    line="$(echo "$out" | grep '^TIMING')"
    echo "$size,1,1,$rep,serial,$(field "$line" time),,,,,$(field "$line" iterations),,no" >> "$raw"
    echo "  serial    n=$size rep=$rep time=$(field "$line" time)s"
}

run_parallel() {  # size procs rep rawfile [hostfile]
    local size=$1 p=$2 rep=$3 raw=$4 hostfile=${5:-} data iter tol out line flags=""
    data="$(dataset_for "$size")"; read -r iter tol <<<"$(params_for "$size")"
    local over="no"
    if [ -n "$hostfile" ]; then
        flags="--hostfile $hostfile --map-by node"
    else
        flags="$(oversub_flag "$p")"; [ -n "$flags" ] && over="yes"
    fi
    # shellcheck disable=SC2086
    out="$(mpirun $flags $MPIRUN_ARGS -np "$p" "$PWD/bin/parallel" "$PWD/$data" $K "$iter" "$tol" \
           "$PWD/outputs/bench/parallel_$size" "$PWD/outputs/bench/serial_$size")" || true
    echo "$out" >> "outputs/logs/parallel_${size}_p$p.log"
    line="$(echo "$out" | grep '^TIMING' || true)"
    if [ -z "$line" ]; then
        echo "  parallel  n=$size p=$p FAILED - see outputs/logs/parallel_${size}_p$p.log"
        echo "$out" | tail -20
        exit 1
    fi
    echo "$size,$p,$(field "$line" machines),$rep,parallel,$(field "$line" time),$(field "$line" comp_avg),$(field "$line" comp_max),$(field "$line" comm_avg),$(field "$line" comm_max),$(field "$line" iterations),$(field "$line" check),$over" >> "$raw"
    echo "  parallel  n=$size p=$p machines=$(field "$line" machines) rep=$rep time=$(field "$line" time)s  $(field "$line" check)"
    if [ "$(field "$line" check)" != "MATCH" ]; then
        echo "  Correctness check did not pass for n=$size p=$p - stopping."
        exit 1
    fi
}

# ---------------------------------------------------- correctness check
correctness() {
    log "Correctness check on the real dataset (10,000 rows): serial vs parallel"
    ./bin/serial data/features.csv $K $REAL_ITER $REAL_TOL outputs/serial > outputs/logs/correctness.txt
    local all_ok=1
    for p in $CHECK_PROCS; do   # 3 checks an uneven split of the rows
        echo "---- p = $p" >> outputs/logs/correctness.txt
        # shellcheck disable=SC2086
        out="$(mpirun $(oversub_flag "$p") $MPIRUN_ARGS -np "$p" ./bin/parallel data/features.csv \
               $K $REAL_ITER $REAL_TOL outputs/parallel outputs/serial)" || true
        echo "$out" >> outputs/logs/correctness.txt
        result="$(echo "$out" | grep '^RESULT:' || echo 'RESULT: (no output)')"
        echo "  p = $p   $result"
        [ "$result" = "RESULT: MATCH" ] || all_ok=0
    done
    if [ "$all_ok" -ne 1 ]; then
        echo "Correctness check FAILED - see outputs/logs/correctness.txt"
        exit 1
    fi
}

# ------------------------------------------------------------- sweep
sweep() {
    echo "$RAW_HEADER" > "$RAW"
    rm -f outputs/logs/serial_*.log outputs/logs/parallel_*.log

    # Every size needed: the real data, the strong-scaling size, and one weak size per p.
    local sizes="10000 $STRONG_SIZE"
    for p in $PROCS; do sizes="$sizes $((WEAK_PER_PROC * p))"; done
    sizes="$(echo $sizes | tr ' ' '\n' | sort -n | uniq | tr '\n' ' ')"

    log "Preparing datasets: $sizes"
    for s in $sizes; do dataset_for "$s" > /dev/null; done

    log "Serial baseline ($REPS runs per size)"
    for s in $sizes; do
        for r in $(seq 1 "$REPS"); do run_serial "$s" "$r"; done
    done

    log "Strong scaling: fixed sizes 10000 and $STRONG_SIZE, p = $PROCS"
    for s in 10000 "$STRONG_SIZE"; do
        for p in $PROCS; do
            for r in $(seq 1 "$REPS"); do run_parallel "$s" "$p" "$r" "$RAW"; done
        done
    done

    log "Weak scaling: $WEAK_PER_PROC rows per process"
    for p in $PROCS; do
        s=$((WEAK_PER_PROC * p))
        [ "$s" -eq "$STRONG_SIZE" ] && continue   # already measured above
        for r in $(seq 1 "$REPS"); do run_parallel "$s" "$p" "$r" "$RAW"; done
    done
}

# --------------------------------------------------- results and plots
results() {
    log "Writing results.csv and plots/"
    "$PYTHON" scripts/make_results.py --strong "10000 $STRONG_SIZE" --weak-per-proc "$WEAK_PER_PROC" \
        --cores "$CORES"
}

# ------------------------------------------------- multi-machine runs
cluster_runs() {
    local hostfile="${1:-}"
    if [ -z "$hostfile" ] || [ ! -f "$hostfile" ]; then
        echo "Usage: ./run.sh cluster cluster/hostfile   (see README.md, Multi-machine run)"
        exit 1
    fi
    local stamp logfile raw="outputs/raw_cluster.csv"
    stamp="$(date +%Y%m%d_%H%M%S)"
    logfile="cluster/run_log_$stamp.txt"
    [ -f "$raw" ] || echo "$RAW_HEADER" > "$raw"

    {
        echo "Multi-machine run, $(date)"
        echo "Launched from: $(hostname)"
        echo "Hostfile ($hostfile):"; cat "$hostfile"
        echo "mpirun: $(mpirun --version | head -1)"
        echo
        log "Correctness check across machines (10,000 rows)"
        ./bin/serial data/features.csv $K $REAL_ITER $REAL_TOL outputs/serial > /dev/null
        for p in $CLUSTER_PROCS; do
            # shellcheck disable=SC2086
            mpirun --hostfile "$hostfile" --map-by node $MPIRUN_ARGS -np "$p" "$PWD/bin/parallel" \
                "$PWD/data/features.csv" $K $REAL_ITER $REAL_TOL "$PWD/outputs/parallel" "$PWD/outputs/serial"
        done

        log "Timed runs across machines: n = $STRONG_SIZE, p = $CLUSTER_PROCS, $REPS runs each"
        # Serial baseline on the launch machine (also the reference for the check).
        # It goes into raw_cluster.csv, so the multi-machine speedup is always
        # measured against the serial time of the same hardware - even if this
        # file is later copied to a different computer.
        for r in $(seq 1 "$REPS"); do run_serial "$STRONG_SIZE" "$r" "$raw"; done
        for p in $CLUSTER_PROCS; do
            for r in $(seq 1 "$REPS"); do run_parallel "$STRONG_SIZE" "$p" "$r" "$raw" "$hostfile"; done
        done
    } 2>&1 | tee "$logfile"
    echo
    echo "Log saved to $logfile"
}

# ------------------------------------------------------------- main
case "$MODE" in
    check)   build; correctness ;;
    all)     build; correctness; sweep; results ;;
    cluster) build; cluster_runs "${2:-}"; results ;;
    *)       echo "Usage: ./run.sh [all|check|cluster <hostfile>]"; exit 1 ;;
esac
log "Done."
