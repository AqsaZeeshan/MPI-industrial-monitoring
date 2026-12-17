# Multi-machine run: setup guide (criterion E)

Goal: run `bin/parallel` across **at least 2 networked PCs** with a hostfile, and save
the log in `cluster/`. Do the steps in order. The machine you type `./run.sh` on is the
**launch machine**. The other PCs are **workers**.

Do the whole setup once, a few days before the demo. Then rehearse it on the same network
you will use in the demo room.

---

## 0. Choose the machines and the network

- **Use the same kind of machine.** Two Apple Silicon Macs work best, or two Linux PCs.
  Avoid mixing an Apple Silicon Mac with an Intel/AMD Linux PC. Open MPI does not
  support mixed CPU architectures by default, and the job will fail or hang.
- **Use the same Open MPI version everywhere.** Run `mpirun --version` on every machine.
  The first two numbers must match (for example 5.0.x with 5.0.x).
- **Use one network that lets devices talk to each other.** University Wi-Fi often blocks
  device-to-device traffic ("client isolation"). The easiest fix is a **phone hotspot** or
  a home router that every machine joins.
- **A Windows teammate** should use a Linux live USB or WSL2 in mirrored networking mode.
  Plain WSL2 sits behind NAT and is hard to reach. Two Macs is simpler.

## 1. Install Open MPI and the project on every machine

macOS:
```bash
brew install open-mpi
mpirun --version
```
Ubuntu / Debian:
```bash
sudo apt install openmpi-bin libopenmpi-dev build-essential
mpirun --version
```

**Put the project at the same absolute path on every machine.** `mpirun` starts the
program on each worker using the same path as on the launch machine. On Macs, a folder
everyone has is `/Users/Shared`:

```bash
# on the launch machine
cp -R ~/mpi-industrial-monitoring /Users/Shared/
cd /Users/Shared/mpi-industrial-monitoring
make                    # builds bin/serial and bin/parallel
```
Copy the folder to each worker at the **same path** (AirDrop, USB, or scp) and run `make`
there too, so every machine has its own `bin/parallel`. On Linux, use a path like
`/opt/mpi-industrial-monitoring` (run `sudo mkdir` first, then `chown` it to your user).

Only the launch machine needs the data. Rank 0 reads the CSV and sends the rows to
the other ranks with `MPI_Scatterv`.

## 2. Find each machine's IP address

macOS (Wi-Fi is usually `en0`):
```bash
ipconfig getifaddr en0
```
Linux:
```bash
hostname -I
```
Write down every IP, for example launch `192.168.1.10` and worker `192.168.1.11`. All the
IPs should share the same first three numbers, which means they are on the same network.

## 3. Turn on SSH on every worker

`mpirun` starts the remote processes through SSH.

- **macOS:** System Settings → General → Sharing → turn on **Remote Login**. Under the
  (i) button, allow your user.
- **Linux:** run `sudo apt install openssh-server`, then `sudo systemctl enable --now ssh`.

## 4. Passwordless SSH from the launch machine to every worker

On the **launch machine**:
```bash
ssh-keygen -t ed25519            # press Enter at every prompt (no passphrase)
ssh-copy-id USER@192.168.1.11    # USER = the login name on that worker; type its password once
ssh USER@192.168.1.11 hostname   # must print the worker's name WITHOUT asking for a password
```
Repeat for each worker. The first connection asks you to accept the host key: type `yes`.

If the login names differ between machines, add this to `~/.ssh/config` on the
launch machine, so `mpirun` uses the right name:
```
Host 192.168.1.11
    User teammate_login_name
```

## 5. Make `mpirun` findable over SSH (macOS workers)

A non-interactive SSH session on macOS does not load Homebrew's PATH. Test it from the
launch machine:
```bash
ssh USER@192.168.1.11 'which mpirun'
```
If this prints nothing, add Homebrew to the PATH **on that worker**:
```bash
echo 'export PATH=/opt/homebrew/bin:$PATH' >> ~/.zshenv
```
Then run the `which` test again from the launch machine. It must print
`/opt/homebrew/bin/mpirun`. An alternative is to add `--prefix /opt/homebrew` to MPIRUN_ARGS.

## 6. Firewall

Open MPI connects on random TCP ports between the machines.

- **macOS:** System Settings → Network → Firewall. Turn it **off** for the duration of
  the run, then turn it back on afterwards. If you keep it on, allow incoming
  connections for `prted`/`orted` and for `bin/parallel` when macOS asks.
- **Linux (ufw):** run `sudo ufw allow from 192.168.1.0/24`, using your network's first three numbers.

## 7. Write the hostfile

On the launch machine:
```bash
cp cluster/hostfile.example cluster/hostfile
```
Edit it. Put the **launch machine first** (rank 0 must run where the data is):
```
192.168.1.10 slots=4
192.168.1.11 slots=4
```
`slots` is how many processes that machine may run. Use its number of cores or fewer.

## 8. Smoke test

```bash
mpirun --hostfile cluster/hostfile --map-by node -np 2 hostname
```
This must print **two different machine names**. `--map-by node` places the ranks
round-robin across the machines, so even p = 2 uses both.

If it hangs, tell Open MPI which network to use. Put in your own subnet:
```bash
# Open MPI 5.x (current Homebrew)
mpirun --hostfile cluster/hostfile --map-by node \
  --mca btl_tcp_if_include 192.168.1.0/24 --prtemca oob_tcp_if_include 192.168.1.0/24 \
  -np 2 hostname
# Open MPI 4.x: use --mca oob_tcp_if_include instead of --prtemca oob_tcp_if_include
```
Then check that the correctness check passes across machines:
```bash
./bin/serial data/features.csv 3 300 1e-6 outputs/serial
mpirun --hostfile cluster/hostfile --map-by node -np 2 \
  "$PWD/bin/parallel" "$PWD/data/features.csv" 3 300 1e-6 "$PWD/outputs/parallel" "$PWD/outputs/serial"
```
It should list ranks on both hosts and print `RESULT: MATCH`.

## 9. The real run (saves the log for the marks)

```bash
MPIRUN_ARGS="--mca btl_tcp_if_include 192.168.1.0/24 --prtemca oob_tcp_if_include 192.168.1.0/24" \
  ./run.sh cluster cluster/hostfile
```
(Leave out `MPIRUN_ARGS` if the plain smoke test worked without it.)

This does three things:
1. It runs the correctness check across the machines with p = 2, 4, 8 and prints
   `RESULT: MATCH` and the rank-to-host list for each.
2. It times n = 1,000,000 with p = 2, 4, 8, 3 runs each, and adds rows with
   `machines = 2` to `results.csv`.
3. It saves everything to `cluster/run_log_<date>_<time>.txt`, which is the evidence you hand in.

Change the process counts with `CLUSTER_PROCS="2 4" ./run.sh cluster cluster/hostfile`.
Keep p no larger than the total number of slots.

Then run `./run.sh` again on the launch machine so the plots show the multi-machine
line next to the single-machine ones. That run keeps the multi-machine rows.

## 10. What to expect and to write in the report

- Over Wi-Fi, every `MPI_Allreduce` crosses the network, so each iteration costs a few
  milliseconds of latency. Expect a **lower speedup than on one machine**, especially for
  the 10,000-row dataset. That is a valid result: explain it in the communication vs.
  computation discussion, using `plots/d_time_breakdown.png` and `outputs/analysis.csv`.
- `MPI_Scatterv` sends the whole dataset over the network once (1,000,000 × 5 doubles
  = 40 MB). That is a large part of the multi-machine time.
- Report the network you used (for example "phone hotspot, Wi-Fi 5") and each machine's core count.

## Troubleshooting

| Symptom | Fix |
|---|---|
| Hangs with no output | Firewall (step 6), or the wrong network interface: add the `*_if_include` options (step 8) |
| `prted: command not found` / `orted: command not found` | PATH on the worker (step 5) |
| `Host key verification failed` / asks for a password | Run `ssh USER@IP` once by hand, and redo step 4 |
| `There are not enough slots available` | Lower p, or raise `slots=` in the hostfile |
| `No such file or directory` for bin/parallel on a worker | The project is not at the same path on that worker, or `make` was not run there (step 1) |
| Version or "unpack" errors | Open MPI versions differ between machines (step 0) |
| Works at home but not at university | Client isolation on the university Wi-Fi: use a hotspot (step 0) |
