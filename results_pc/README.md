# Results from PC 1 (Windows + WSL2), single machine

Kept separate from the Mac's `results.csv` and `plots/`. The two-PC run is in `cluster/`.

- Machine: `DESKTOP-O344P93`, Intel Core i5-8350U (4 cores / 8 threads), Windows 11,
  WSL2 Ubuntu 26.04, gcc 15.2, Open MPI 5.0.10.
- `raw_runs.csv`: single-PC sweep (`./run.sh`, 3 runs each, 24 December 2026), run with
  `MPIRUN_ARGS="--mca btl self,sm --use-hwthread-cpus"` for p = 1, 2, 4, 6, 8, 10, 12, 16.
  p = 8 uses all 8 hardware threads (4 physical cores); p = 10, 12, 16 are
  oversubscribed (`--oversubscribe`, marked in the file). Speedup peaks at p = 8.
- `results.csv`, `analysis.csv`: the medians, the timing breakdown and the parallel overhead.
- `plots/`: made with
  `python3 scripts/make_results.py --strong "10000 1000000" --weak-per-proc 250000 --cores 8`
  from `raw_runs.csv` and `cluster/raw_cluster.csv` (copy both into `outputs/` first), so
  they also show the two-PC line for comparison.
