# PC 1 sweep: raw timings and analysis

The summary of this sweep is the top-level `results.csv` (rows with `machines` = 1) and
the plots in `plots/`. This folder keeps the inputs and the detailed analysis. The two-PC
run is in `cluster/`.

- Machine: `DESKTOP-O344P93`, Intel Core i5-8350U (4 cores / 8 threads), Windows 11,
  WSL2 Ubuntu 26.04, gcc 15.2, Open MPI 5.0.10.
- `raw_runs.csv`: single-PC sweep (`./run.sh`, 3 runs each, 24 December 2026), run with
  `MPIRUN_ARGS="--mca btl self,sm --use-hwthread-cpus"` for p = 1, 2, 4, 6, 8, 10, 12, 16.
  p = 8 uses all 8 hardware threads (4 physical cores); p = 10, 12, 16 are
  oversubscribed (`--oversubscribe`, marked in the file). Speedup peaks at p = 8.
- `analysis.csv`: timing breakdown, load imbalance, Karp-Flatt and parallel overhead.
- `results.csv` and `plots/` are made with
  `python3 scripts/make_results.py --strong "10000 1000000" --weak-per-proc 250000 --cores 8`
  from `raw_runs.csv` and `cluster/raw_cluster.csv` (copy both into `outputs/` first), so
  the plots also show the two-PC line for comparison.
