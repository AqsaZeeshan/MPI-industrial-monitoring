# Two-PC MPI run: two Windows PCs (WSL2)

PC 1 is the **launch machine**: `./run.sh cluster` is typed there. PC 2
is the **worker**. Both use Ubuntu inside WSL2, so it is Linux + Open MPI as the brief
requires. The versions are pinned to what PC 1 has.

## What PC 2 needs installed (versions must match PC 1)

| Thing | Version | How to check |
|---|---|---|
| Windows | Windows 11, 22H2 or newer (needed for mirrored networking) | `winver` |
| WSL | 2 (any recent version; PC 1 has 3.0.5) | `wsl --version` |
| Ubuntu in WSL | **26.04 LTS** (the plain `Ubuntu` package) | `grep VERSION= /etc/os-release` |
| Open MPI | **5.0.x** (PC 1 has 5.0.10, from Ubuntu 26.04) | `mpirun --version` |
| gcc, git, python3 | whatever Ubuntu 26.04 installs | |
| openssh-server | whatever Ubuntu 26.04 installs | `systemctl is-active ssh` |

Do **not** install `Ubuntu-24.04`: it ships Open MPI 4.1, which can't talk to 5.0.

## PC 2 steps (worker PC)

**F1. Install Ubuntu** (PowerShell as Administrator), then restart the PC:
```powershell
wsl --install -d Ubuntu
```
Open Ubuntu from the Start menu and create a Linux user (any name, for example `mpi`).
Send that user name to whoever runs PC 1.

**F2. Mirrored networking.** Create the file `C:\Users\<you>\.wslconfig` with:
```
[wsl2]
networkingMode=mirrored
```
Then in PowerShell: `wsl --shutdown`, and open Ubuntu again.

**F3. Firewall** (PowerShell as Administrator). This lets other PCs on the network
connect into WSL. Turn it back with `-DefaultInboundAction Block` after the project.
```powershell
Set-NetFirewallHyperVVMSetting -Name '{40E0AC32-46A5-438A-A0B2-2B479E8F2E90}' -DefaultInboundAction Allow
```
Also set the Wi-Fi to **Private**: Settings → Network & internet → Wi-Fi → (your network) →
Network profile type → Private.

**F4. Install the tools** (in Ubuntu):
```bash
sudo apt update
sudo apt install -y build-essential openmpi-bin libopenmpi-dev openssh-server git python3
sudo systemctl enable --now ssh
mpirun --version        # must say 5.0.x
hostname -I             # this PC's IP address: send it to PC 1
```
`hostname -I` must show the same kind of address as Windows (for example `192.168.0.x`).
A `172.x` address means mirrored mode isn't on: redo F2.

**F5. Get the project at the shared path** (in Ubuntu). The path must be exactly this,
on both PCs:
```bash
sudo mkdir -p /opt/mpi-industrial-monitoring
sudo chown $USER:$USER /opt/mpi-industrial-monitoring
git clone https://github.com/AqsaZeeshan/MPI-industrial-monitoring.git /opt/mpi-industrial-monitoring
cd /opt/mpi-industrial-monitoring
./run.sh check          # builds bin/serial and bin/parallel, must print RESULT: MATCH
```

**F6. Let PC 1 log in without a password** (in Ubuntu). Paste PC 1's public key
(he sends it; it is one line starting with `ssh-ed25519`):
```bash
mkdir -p ~/.ssh && chmod 700 ~/.ssh
echo 'PASTE-PC1-PUBLIC-KEY-HERE' >> ~/.ssh/authorized_keys
chmod 600 ~/.ssh/authorized_keys
```

Keep Ubuntu open (or run `wsl` once) during the run, so the SSH server is up.

## PC 1 steps (launch PC)

Set up on PC 1: Ubuntu 26.04, Open MPI 5.0.10, SSH server, the project at
`/opt/mpi-industrial-monitoring` (built), and an SSH key. Show the key to send to PC 2:
```bash
cat ~/.ssh/id_ed25519.pub
```

**A1. Tell SSH PC 2's user name** (replace both values):
```bash
cat >> ~/.ssh/config <<'EOF'
Host PC2-IP
    User PC2-LINUX-USER
EOF
ssh PC2-IP hostname       # type "yes" once; must print PC 2's name, no password
```

**A2. Hostfile.** `nano /opt/mpi-industrial-monitoring/cluster/hostfile` and make it:
```
MY-IP slots=8
PC2-IP slots=8
```
Your IP first (from `hostname -I`). Set PC 2's slots to its core count.

**A3. Smoke test, then the real run.** Replace `192.168.1.0/24` with your network (the
first three numbers of both IPs, then `.0/24`). This `MPIRUN_ARGS` replaces the one-PC
setting from `~/.bashrc`, which turns network transport off.
```bash
cd /opt/mpi-industrial-monitoring
export MPIRUN_ARGS="--mca btl_tcp_if_include 192.168.1.0/24 --mca btl_tcp_disable_family 6"
mpirun --hostfile cluster/hostfile --map-by node $MPIRUN_ARGS -np 2 hostname    # two different names
CLUSTER_PROCS="2 4 8 12 16" ./run.sh cluster cluster/hostfile
```
`btl_tcp_disable_family 6` is needed on PC 1: its WSL network (fallback
"consomme" mode, because mirrored mode fails on that PC) also has an IPv6 address
that the other laptop can't reach, and without this flag MPI picks it and the run
fails with "processes cannot reach each other".

Tested 2026-12-25 on a home Wi-Fi: PC 1 `192.168.1.111`, PC 2
(`habib@Arfah`) `192.168.1.116`, `~/.ssh/config` has `Host arfah` with that IP and
`User habib`. If PC 2's IP changes, update `~/.ssh/config` too: otherwise mpirun logs in
with the wrong user name and hangs without an error.

The log is saved to `cluster/run_log_<date>_<time>.txt`, which is the evidence for the
mark. Both PCs must be on the same Wi-Fi. University Wi-Fi often blocks PC-to-PC
traffic, so use a phone hotspot if the smoke test hangs.
