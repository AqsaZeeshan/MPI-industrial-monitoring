# Multi-machine run: setup guide (criterion E)

Goal: run `bin/parallel` across **at least 2 networked PCs** with a hostfile, and save
the log in `cluster/`. Do the steps in order. The machine you type `./run.sh` on is the
**launch machine**. The other PCs are **workers**.

Do the whole setup once, a few days before the demo. Then rehearse it on the same network
you will use in the demo room.

---

> **Your machines are Windows PCs?** Skip to
> [Two Windows PCs (WSL2 Ubuntu)](#two-windows-pcs-wsl2-ubuntu) at the end. A Mac and a Windows PC
> cannot be used together: Open MPI does not mix Apple Silicon (ARM) and Intel/AMD (x86) machines.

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

---

## Two Windows PCs (WSL2 Ubuntu)

Use this when the two machines are Windows laptops. Each PC runs Ubuntu inside WSL2, so the
project runs on Linux + Open MPI exactly as the brief requires. Your single-machine results
from the Mac stay as they are: this run only **adds** the multi-machine rows.

**Needs Windows 11 (22H2 or newer)** on both PCs, for WSL "mirrored" networking. On Windows 10,
boot both PCs from an **Ubuntu live USB** instead and start at step W4.

**W1. Install Ubuntu in WSL** (PowerShell as Administrator, on both PCs, then restart):
```powershell
wsl --install -d Ubuntu-24.04
```
When Ubuntu opens, create a Linux user. **Use the same user name on both PCs** (for example
`mpi`). That way the project path `/home/mpi/mpi-industrial-monitoring` is identical on both.

**W2. Mirrored networking**, so Ubuntu uses the PC's real network address. In Windows, create
the file `C:\Users\<you>\.wslconfig` containing:
```
[wsl2]
networkingMode=mirrored
```
Then, in PowerShell, run `wsl --shutdown` and open Ubuntu again.

**W3. Firewall** (PowerShell as Administrator, on both PCs). Allow incoming connections to WSL:
```powershell
Set-NetFirewallHyperVVMSetting -Name '{40E0AC32-46A5-438A-A0B2-2B479E8F2E90}' -DefaultInboundAction Allow
```
Also make sure the Wi-Fi network is set to **Private** in Windows settings, or turn Windows
Defender Firewall off for the duration of the run, then turn it back on.

**W4. Install the tools** (in Ubuntu, on both PCs):
```bash
sudo apt update
sudo apt install -y build-essential openmpi-bin libopenmpi-dev openssh-server python3-venv git
sudo service ssh start
mpirun --version        # must be the same on both PCs (Ubuntu 24.04 gives 4.1.x)
hostname -I             # this PC's IP address - write it down
```

**W5. Get the project** (in Ubuntu, on both PCs, at the same path):
```bash
cd ~
git clone https://github.com/AqsaZeeshan/MPI-industrial-monitoring.git mpi-industrial-monitoring
cd mpi-industrial-monitoring
python3 scripts/preprocess.py      # makes data/features.csv and labels.csv
make                               # builds bin/serial and bin/parallel
```
(Commit and push from the Mac first, so the clone has `run.sh` and the new code.)

**W6. Passwordless SSH from PC 1 to PC 2** (in Ubuntu on PC 1):
```bash
ssh-keygen -t ed25519              # press Enter at every prompt
ssh-copy-id mpi@<PC2-IP>
ssh mpi@<PC2-IP> hostname          # must print PC 2's name without a password
```

**W7. Hostfile** on PC 1: copy `cluster/hostfile.example` to `cluster/hostfile`, then put PC 1's IP
first and PC 2's IP second. Set `slots` to each PC's core count (in Windows, Task Manager → Performance → CPU
shows "Cores").

**W8. Smoke test, then the real run** (on PC 1, in the project folder). Replace `192.168.1.0/24` with your
network (the first three numbers of the IPs, then `.0/24`):
```bash
mpirun --hostfile cluster/hostfile --map-by node -np 2 hostname        # two different names
export MPIRUN_ARGS="--mca btl_tcp_if_include 192.168.1.0/24 --mca oob_tcp_if_include 192.168.1.0/24"
./run.sh cluster cluster/hostfile
```
This saves `cluster/run_log_<date>_<time>.txt` and `outputs/raw_cluster.csv`. The serial
baseline for these runs is measured on PC 1, so speedup compares like with like.

**W9. Bring the results back to the Mac.** Copy these two files from PC 1 into the same places in the
Mac project. Use a USB stick, email, or git (`git add -f outputs/raw_cluster.csv`):
- `cluster/run_log_<date>_<time>.txt`
- `outputs/raw_cluster.csv`

Then, on the Mac:
```bash
source .venv/bin/activate
python3 scripts/make_results.py --cores <your Mac core count>
```
`results.csv` and the plots now include the multi-machine rows (machines = 2). Those rows
use PC 1's serial time, not the Mac's. In the report, state that the multi-machine experiment ran on
two Windows PCs (CPU, cores, network) and that its speedup is measured against PC 1's serial time.

Windows troubleshooting: if `ssh` or `mpirun` hangs, re-check W2 (mirrored mode) and W3 (firewall). If `hostname -I`
shows a `172.x` address, mirrored mode is not active (`wsl --shutdown`, then check `.wslconfig`).
Reference: [Microsoft: WSL networking](https://learn.microsoft.com/en-us/windows/wsl/networking).
