# Parallel Industrial Machine Condition Monitoring: K-means with MPI

Serial and MPI-parallel K-means (K = 3) on the 5 standardized sensor features of the
AI4I 2020 Predictive Maintenance dataset (S. Matzka, UCI Machine Learning Repository,
2020), included as `data/ai4i2020.csv`. Problem 5 of the semester project. All code is our
group's own; it uses only MPI and the C and Python standard libraries (plus matplotlib
for the plots).

## Machines used

| Machine | CPU | Cores | OS | Open MPI |
|---|---|---|---|---|
| PC 1 (`DESKTOP-O344P93`): single-machine sweep (`results.csv`, `plots/`) and launch PC of the multi-machine run | Intel Core i5-8350U | 4 cores / 8 threads | Windows 11 + WSL2 Ubuntu 26.04, gcc 15.2 | 5.0.10 |
| PC 2 (`Arfah`): worker PC of the multi-machine run | Intel Core i7-11850H | 8 cores / 16 threads | Windows 11 + WSL2 Ubuntu 26.04 | 5.0.10 |

The multi-machine run used the two Windows PCs on the same home Wi-Fi, 8 slots each
(`cluster/hostfile`), with p = 2, 4, 8, 12 and 16. Its log is `cluster/run_log_20261225_002326.txt` and its raw timings
are `cluster/raw_cluster.csv`. Its speedup is measured against the launch PC's own serial
time. Everything from this run is in `cluster/` (see `cluster/README.md`).
The exact command used (on the launch PC, in `/opt/mpi-industrial-monitoring`):

```bash
CLUSTER_PROCS="2 4 8 12 16" \
MPIRUN_ARGS="--mca btl_tcp_if_include 192.168.1.0/24 --mca btl_tcp_disable_family 6" \
  ./run.sh cluster cluster/hostfile
```

## How to run

Requirements: a C compiler, Open MPI (`mpicc`, `mpirun`), Python 3. The plots also need
matplotlib (`python3 -m pip install matplotlib`).

```bash
./run.sh            # everything: build, correctness check, strong + weak scaling sweep,
                    # results.csv and plots/  (about 1-2 minutes)
./run.sh check      # build + correctness check only (use this in the live demo)
./run.sh cluster cluster/hostfile    # multi-machine run, see "Multi-machine run" below
```

Settings can be changed on the command line, for example `REPS=5 PROCS="1 2 4" ./run.sh`.
See the top of `run.sh` for the full list.

Running the programs by hand:

```bash
mkdir -p bin
cc    -O2 -std=c99 -o bin/serial   src/serial.c   -lm     # or just ./run.sh check
mpicc -O2 -std=c99 -o bin/parallel src/parallel.c -lm
./bin/serial   data/features.csv 3 300 1e-6 outputs/serial
mpirun -np 4 ./bin/parallel data/features.csv 3 300 1e-6 outputs/parallel outputs/serial
```

Arguments: `input.csv K max_iterations tolerance output_prefix` and, for the parallel
program, `serial_prefix`: the serial output it checks itself against.

## Correctness check

`bin/parallel` reads the serial program's output (`<serial_prefix>_centroids.csv` and
`_assignments.csv`) and compares it element by element: every centroid coordinate must
be within 1e-6 and every one of the n cluster labels must be identical. It prints
`RESULT: MATCH` or `RESULT: MISMATCH`. `./run.sh check` runs this for p = 1, 2, 3, 4, 8 and 10.
p = 3 checks a split where the rows don't divide evenly.

## Timing method

- `MPI_Wtime`, with an `MPI_Barrier` before the clock starts.
- The timed region is computation and communication: `Scatterv` of the rows, all
  iterations, the final pass and `Gatherv`. File reading and writing are reported separately.
- Each configuration runs `REPS` times (default 3) and `results.csv` reports the median.
- `parallel.c` also measures, per rank, time in computation and time inside MPI calls.
  These numbers go to `outputs/analysis.csv` and `plots/d_time_breakdown.png`.
- `--oversubscribe` is added only when p is larger than the number of cores (hardware
  threads). Those runs are marked in `outputs/raw_runs.csv` and noted under the plots. On
  PC 1 (8 hardware threads) that is p = 10, 12 and 16.
- Parallel overhead is reported as T_o = p * T_parallel - T_serial (total), and
  T_parallel - T_serial / p per process (`outputs/analysis.csv`, `plots/e_overhead.png`).

## Experiments

| Experiment | Dataset size | p |
|---|---|---|
| Strong scaling | 10,000 (real data) and 1,000,000 (fixed) | 1, 2, 4, 6, 8, 10, 12, 16 |
| Weak scaling | 250,000 rows per process: 250k up to 4M | 1, 2, 4, 6, 8, 10, 12, 16 |
| Multi-machine | 1,000,000 | 2, 4, 8, 12, 16 across the two PCs (`CLUSTER_PROCS`, default 2 4 8) |

The sweep goes past the number of cores on purpose, to show where the speedup stops.
On PC 1 it peaks at p = 8 (its hardware threads) and drops from p = 10 on.

The real dataset has only 10,000 rows. The larger datasets are made by
`scripts/generate_data.py`: it resamples the real standardized rows and adds small
Gaussian noise (sd 0.01), so the cluster structure stays the same. They are used only
for timing. On these generated datasets K-means runs a fixed 20 iterations (tolerance 0),
so every size does the same work per row, which keeps the weak-scaling comparison fair.
The real 10,000 rows use the normal stopping rule (tolerance 1e-6, at most 300 iterations).

## Outputs

| File | Contents |
|---|---|
| `results.csv` | size, procs, machines, time_serial, time_parallel, speedup, efficiency (efficiency = speedup / p, 1.0 = perfect) |
| `outputs/analysis.csv` | communication share, load imbalance (max/avg computation time), weak-scaling efficiency, Karp-Flatt serial fraction (for Amdahl), parallel overhead (total, per process, share) |
| `plots/a_speedup_vs_processes.png` | (a) speedup vs. processes |
| `plots/b_efficiency_vs_processes.png` | (b) efficiency vs. processes |
| `plots/c_strong_vs_weak_scaling.png` | (c) strong vs. weak scaling efficiency |
| `plots/d_time_breakdown.png` | extra, made by run.sh: computation vs. communication time |
| `plots/e_overhead.png` | extra, made by run.sh: parallel overhead vs. processes |
| `outputs/logs/correctness.txt` | full output of the correctness check |
| `cluster/run_log_*.txt` | multi-machine run logs (hostfile, rank-to-host placement, RESULT, timings) |

## Multi-machine run

Requirements: every machine has the same Open MPI version (5.0.10 here) and the project
built at the same absolute path (`/opt/mpi-industrial-monitoring`), the launch machine can
`ssh` to the others without a password (if the user name differs, map it in
`~/.ssh/config`), and all machines are on the same network.

```bash
nano cluster/hostfile      # one line per machine: <IP> slots=<N>
mpirun --hostfile cluster/hostfile --map-by node -np 2 \
  --mca btl_tcp_if_include 192.168.1.0/24 --mca btl_tcp_disable_family 6 hostname   # smoke test
CLUSTER_PROCS="2 4 8 12 16" \
MPIRUN_ARGS="--mca btl_tcp_if_include 192.168.1.0/24 --mca btl_tcp_disable_family 6" \
  ./run.sh cluster cluster/hostfile
```

`btl_tcp_if_include` keeps MPI on the shared network and `btl_tcp_disable_family 6`
turns off IPv6, which WSL exposes but the other machine cannot reach.

## Layout

```
src/serial.c            serial baseline (ground truth)
src/parallel.c          MPI version with the built-in correctness check
run.sh                  one-command build + check + sweep + results + plots
scripts/preprocess.py   AI4I CSV -> data/features.csv, data/labels.csv
scripts/generate_data.py   larger benchmark datasets
scripts/make_results.py    raw timings -> results.csv, analysis.csv, plots
results.csv, plots/     PC 1 single-machine results, plus the 5 two-PC rows (machines = 2)
results_pc/             PC 1 raw timings (raw_runs.csv) and analysis.csv
cluster/                the two-PC run: hostfile, log, raw and summary timings
report.pdf              the report
```
