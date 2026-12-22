# Results from PC 1 (Windows + WSL2) and the two-PC run

Kept separate from the Mac's `results.csv` and `plots/`, which stay as they are.

- Machine: `DESKTOP-O344P93`, Intel Core i5-8350U (4 cores / 8 threads), Windows 11,
  WSL2 Ubuntu 26.04, gcc 15.2, Open MPI 5.0.10.
- `raw_runs.csv`: single-PC sweep (`./run.sh`, median of 3), run with
  `MPIRUN_ARGS="--mca btl self,sm --use-hwthread-cpus"`. p = 8 uses 8 hardware threads
  on 4 physical cores (no `--oversubscribe`).
- `raw_cluster.csv`: the two-PC run (`./run.sh cluster cluster/hostfile`) with worker
  `Arfah` (Intel Core i7-11850H, 8 cores / 16 threads), log
  `cluster/run_log_20261222_232205.txt`.
- `results.csv`, `analysis.csv`, `plots/`: made from the two raw files with
  `python3 scripts/make_results.py --strong "10000 1000000" --weak-per-proc 250000 --cores 8`
  (copy both raw files into `outputs/` first).
