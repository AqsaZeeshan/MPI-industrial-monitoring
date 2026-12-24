# Multi-machine run (two PCs)

Everything from the two-PC run is in this folder, separate from the single-machine
results (`results.csv` and `plots/` from the Mac, `results_pc/` from PC 1).

| File | What it is |
|---|---|
| `hostfile` | The two machines used: `192.168.0.111` (launch PC `DESKTOP-O344P93`) and `192.168.0.113` (worker `Arfah`), 4 slots each |
| `hostfile.example` | Template to copy when setting up other machines |
| `run_log_20261222_232205.txt` | Full log: both hostnames, `RESULT: MATCH` at p = 2, 4, 8, and the 9 timed runs |
| `raw_cluster.csv` | One row per timed run (3 serial + 9 parallel), as written by `./run.sh cluster` |
| `results_cluster.csv` | Median of 3 per process count: speedup, efficiency, communication share, load imbalance |
| `SETUP.md` | Step-by-step setup for the two Windows PCs (WSL2 Ubuntu 26.04, Open MPI 5.0.10) |

Command used, on the launch PC in `/opt/mpi-industrial-monitoring`:

```bash
MPIRUN_ARGS="--mca btl_tcp_if_include 192.168.0.0/24 --mca btl_tcp_disable_family 6" \
  ./run.sh cluster cluster/hostfile
```

`./run.sh cluster` writes its timings to `outputs/raw_cluster.csv`; the copy here is the
one from the run above. The speedup uses the launch PC's own serial time (0.313 s). The
same 3 rows also appear in the top-level `results.csv` (`machines` = 2).
