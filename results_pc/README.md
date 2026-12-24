# Results from PC 1 (Windows + WSL2), single machine

Kept separate from the Mac's `results.csv` and `plots/`. The two-PC run is in `cluster/`.

- Machine: `DESKTOP-O344P93`, Intel Core i5-8350U (4 cores / 8 threads), Windows 11,
  WSL2 Ubuntu 26.04, gcc 15.2, Open MPI 5.0.10.
- `raw_runs.csv`: single-PC sweep (`./run.sh`, median of 3), run with
  `MPIRUN_ARGS="--mca btl self,sm --use-hwthread-cpus"`. p = 8 uses 8 hardware threads
  on 4 physical cores (no `--oversubscribe`).
- `results.csv`, `analysis.csv`: the medians and the timing breakdown for that sweep.
- `plots/`: made with
  `python3 scripts/make_results.py --strong "10000 1000000" --weak-per-proc 250000 --cores 8`
  from `raw_runs.csv` and `cluster/raw_cluster.csv` (copy both into `outputs/` first), so
  they also show the two-PC line for comparison.
