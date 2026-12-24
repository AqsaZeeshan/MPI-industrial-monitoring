"""
Turn the raw timings written by run.sh into results.csv, an analysis table
and the plots.

Inputs:   outputs/raw_runs.csv      (single-machine runs, rewritten by ./run.sh)
          outputs/raw_cluster.csv   (multi-machine runs, appended by ./run.sh cluster)
Outputs:  results.csv               size, procs, machines, time_serial, time_parallel,
                                    speedup, efficiency  (median of the repeated runs)
          outputs/analysis.csv      the same plus computation/communication split,
                                    load imbalance, weak-scaling efficiency, the
                                    Karp-Flatt serial fraction and the parallel overhead
          plots/a_speedup_vs_processes.png
          plots/b_efficiency_vs_processes.png
          plots/c_strong_vs_weak_scaling.png
          plots/d_time_breakdown.png  (extra: computation vs communication)
          plots/e_overhead.png        (extra: parallel overhead vs processes)

Definitions:
  speedup    S = T_serial / T_parallel          (same dataset size)
  efficiency E = S / p                          (1.0 = perfect)
  weak-scaling efficiency  E_w = T_parallel(N0, 1) / T_parallel(p * N0, p)
  Karp-Flatt serial fraction  f = (1/S - 1/p) / (1 - 1/p)   -> Amdahl limit 1/f
  parallel overhead  T_o = p * T_parallel - T_serial   (total time all p processes
                     spend beyond the serial work: communication, waiting, idle
                     cores, start-up); per process: T_parallel - T_serial / p

results.csv and analysis.csv need only the standard library; the plots need
matplotlib (python3 -m pip install matplotlib).
"""

import argparse
import csv
import os
import statistics
from collections import defaultdict

RAW_FILES = ["outputs/raw_runs.csv", "outputs/raw_cluster.csv"]


def read_raw():
    rows = []
    for path in RAW_FILES:
        if os.path.exists(path):
            with open(path, newline="") as f:
                for r in csv.DictReader(f):
                    r["source"] = "cluster" if "cluster" in path else "local"
                    rows.append(r)
    return rows


def med(values):
    values = [float(v) for v in values if v not in ("", None)]
    return statistics.median(values) if values else None


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--strong", default="10000 1000000", help="strong-scaling sizes")
    ap.add_argument("--weak-per-proc", type=int, default=250000)
    ap.add_argument("--cores", type=int, default=0)
    args = ap.parse_args()
    strong_sizes = [int(s) for s in args.strong.split()]
    n0 = args.weak_per_proc

    raw = read_raw()
    if not raw:
        raise SystemExit("No raw timings found - run ./run.sh first.")

    # Serial baselines are kept per source file: a multi-machine run is compared
    # with the serial time measured on ITS launch machine (raw_cluster.csv),
    # single-machine runs with raw_runs.csv.
    serial_times = defaultdict(list)
    par = defaultdict(lambda: defaultdict(list))
    oversub = defaultdict(bool)
    for r in raw:
        size = int(r["size"])
        if r["program"] == "serial":
            serial_times[(r["source"], size)].append(r["time"])
        else:
            key = (size, int(r["procs"]), int(r["machines"]))
            for col in ("time", "comp_avg", "comp_max", "comm_avg", "comm_max"):
                par[key][col].append(r[col])
            par[key]["runs"].append(1)
            oversub[key] |= r.get("oversubscribed") == "yes"

    t_serial = {key: med(v) for key, v in serial_times.items()}

    # ---------------- results.csv (exact columns required by the brief)
    table = []
    for (size, p, machines), cols in sorted(par.items(), key=lambda kv: (kv[0][2], kv[0][0], kv[0][1])):
        tp = med(cols["time"])
        source = "cluster" if machines > 1 else "local"
        ts = t_serial.get((source, size)) or t_serial.get(("local", size))
        speedup = ts / tp if ts and tp else None
        eff = speedup / p if speedup else None
        table.append({
            "size": size, "procs": p, "machines": machines,
            "time_serial": ts, "time_parallel": tp, "speedup": speedup, "efficiency": eff,
            "comp_avg": med(cols["comp_avg"]), "comp_max": med(cols["comp_max"]),
            "comm_avg": med(cols["comm_avg"]), "comm_max": med(cols["comm_max"]),
            "runs": len(cols["runs"]), "oversubscribed": oversub[(size, p, machines)],
        })

    def fmt(v, digits=6):
        return "" if v is None else ("%.*f" % (digits, v))

    with open("results.csv", "w", newline="") as f:
        w = csv.writer(f)
        w.writerow(["size", "procs", "machines", "time_serial", "time_parallel", "speedup",
                    "efficiency"])
        for t in table:
            w.writerow([t["size"], t["procs"], t["machines"], fmt(t["time_serial"]),
                        fmt(t["time_parallel"]), fmt(t["speedup"], 4), fmt(t["efficiency"], 4)])

    # ---------------- analysis.csv
    single = {(t["size"], t["procs"]): t for t in table if t["machines"] == 1}
    weak_base = single.get((n0, 1))
    with open("outputs/analysis.csv", "w", newline="") as f:
        w = csv.writer(f)
        w.writerow(["experiment", "size", "procs", "machines", "runs", "time_serial",
                    "time_parallel", "speedup", "efficiency", "weak_efficiency",
                    "comp_avg", "comp_max", "comm_avg", "comm_max", "comm_share",
                    "load_imbalance", "karp_flatt_serial_fraction", "overhead_total",
                    "overhead_per_proc", "overhead_share", "oversubscribed"])
        for t in table:
            p = t["procs"]
            kinds = []
            if t["machines"] > 1:
                kinds.append("multi-machine")
            if t["machines"] == 1 and t["size"] in strong_sizes:
                kinds.append("strong")
            if t["machines"] == 1 and t["size"] == n0 * p:
                kinds.append("weak")
            weak_eff = None
            if "weak" in kinds and weak_base:
                weak_eff = weak_base["time_parallel"] / t["time_parallel"]
            comm_share = t["comm_avg"] / t["time_parallel"] if t["comm_avg"] is not None else None
            imbalance = (t["comp_max"] / t["comp_avg"]) if t["comp_avg"] else None
            kf = None
            if t["speedup"] and p > 1:
                kf = (1 / t["speedup"] - 1 / p) / (1 - 1 / p)
            t["weak_eff"], t["kf"], t["kinds"] = weak_eff, kf, kinds
            ov_tot = ov_pp = ov_share = None
            if t["time_serial"] and t["time_parallel"]:
                ov_tot = p * t["time_parallel"] - t["time_serial"]
                ov_pp = t["time_parallel"] - t["time_serial"] / p
                ov_share = ov_pp / t["time_parallel"]
            t["ov_tot"], t["ov_pp"], t["ov_share"] = ov_tot, ov_pp, ov_share
            w.writerow(["+".join(kinds) or "other", t["size"], p, t["machines"], t["runs"],
                        fmt(t["time_serial"]), fmt(t["time_parallel"]), fmt(t["speedup"], 4),
                        fmt(t["efficiency"], 4), fmt(weak_eff, 4), fmt(t["comp_avg"]),
                        fmt(t["comp_max"]), fmt(t["comm_avg"]), fmt(t["comm_max"]),
                        fmt(comm_share, 4), fmt(imbalance, 4), fmt(kf, 4),
                        fmt(ov_tot), fmt(ov_pp), fmt(ov_share, 4),
                        "yes" if t["oversubscribed"] else "no"])

    # ---------------- console summary
    print("results.csv (median of repeated runs):")
    print("  %9s %5s %8s %12s %13s %8s %10s" % ("size", "procs", "machines", "time_serial",
                                                 "time_parallel", "speedup", "efficiency"))
    for t in table:
        print("  %9d %5d %8d %12s %13s %8s %10s%s" % (
            t["size"], t["procs"], t["machines"], fmt(t["time_serial"]), fmt(t["time_parallel"]),
            fmt(t["speedup"], 3), fmt(t["efficiency"], 3),
            "  (oversubscribed)" if t["oversubscribed"] else ""))
    big = max(strong_sizes)
    kfs = [t["kf"] for t in table if t["machines"] == 1 and t["size"] == big and t["kf"] is not None]
    if kfs:
        f_est = statistics.median(kfs)
        limit = ("%.1fx" % (1 / f_est)) if f_est > 0 else "not bounded by these runs"
        print("\nAmdahl (strong scaling, n=%d): median Karp-Flatt serial fraction f = %.4f, "
              "speedup limit 1/f = %s" % (big, f_est, limit))
    print("Wrote results.csv and outputs/analysis.csv")

    # ---------------- plots
    try:
        import matplotlib
        matplotlib.use("Agg")
        import matplotlib.pyplot as plt
    except ImportError:
        print("matplotlib is not installed, so plots/ was not updated. "
              "Install it with:  python3 -m pip install matplotlib   then run:  ./run.sh")
        return

    # Validated categorical palette (fixed order), plus neutral ink for the ideal line.
    series_colors = ["#257de0", "#f47230", "#00b894"]
    ideal_color, text2 = "#666666", "#666666"
    plt.rcParams.update({
        "font.size": 11, "axes.edgecolor": "#bbbbbb", "axes.labelcolor": "#191919",
        "xtick.color": text2, "ytick.color": text2, "axes.spines.top": False,
        "axes.spines.right": False, "axes.grid": True, "grid.color": "#e6e6e6",
        "grid.linewidth": 0.8, "legend.frameon": False, "figure.dpi": 150,
    })
    os.makedirs("plots", exist_ok=True)
    note = ""
    if any(t["oversubscribed"] for t in table):
        note = "Runs with p > %d cores used --oversubscribe" % args.cores

    def strong_series(size):
        pts = sorted((t["procs"], t) for t in table if t["machines"] == 1 and t["size"] == size)
        return [p for p, _ in pts], [t for _, t in pts]

    def cluster_series():
        pts = sorted((t["procs"], t) for t in table
                     if t["machines"] > 1 and t["size"] == big)
        return [p for p, _ in pts], [t for _, t in pts]

    def finish(ax, fig, path, title, ylabel):
        ax.set_title(title, loc="left", fontsize=12, color="#191919")
        ax.set_xlabel("Number of MPI processes (p)")
        ax.set_ylabel(ylabel)
        ax.legend(loc="best")
        if note:
            fig.text(0.01, 0.01, note, fontsize=8, color=text2)
        fig.tight_layout(rect=(0, 0.03, 1, 1))
        fig.savefig(path)
        plt.close(fig)
        print("Wrote", path)

    all_p = sorted({t["procs"] for t in table})

    # (a) speedup
    fig, ax = plt.subplots(figsize=(7, 4.5))
    ax.plot(all_p, all_p, "--", color=ideal_color, lw=1.5, label="Ideal (S = p)")
    for i, size in enumerate(sorted(strong_sizes)):
        ps, ts = strong_series(size)
        if ps:
            ax.plot(ps, [t["speedup"] for t in ts], "-o", color=series_colors[i], lw=2, ms=7,
                    label="n = {:,} rows".format(size))
    cp, ct = cluster_series()
    if cp:
        ax.plot(cp, [t["speedup"] for t in ct], "-s", color=series_colors[2], lw=2, ms=7,
                label="n = {:,}, {} machines".format(big, ct[0]["machines"]))
    ax.set_xticks(all_p)
    measured = [t["speedup"] for t in table if t["speedup"]]
    if measured and max(all_p) > 2 * max(measured):
        # Keep the measured curves readable: the ideal line runs off the top.
        ax.set_ylim(0, max(3.0, 1.6 * max(measured)))
    finish(ax, fig, "plots/a_speedup_vs_processes.png", "(a) Speedup vs. processes (strong scaling)",
           "Speedup  T_serial / T_parallel")

    # (b) efficiency
    fig, ax = plt.subplots(figsize=(7, 4.5))
    ax.axhline(100, ls="--", color=ideal_color, lw=1.5, label="Ideal (100%)")
    for i, size in enumerate(sorted(strong_sizes)):
        ps, ts = strong_series(size)
        if ps:
            ax.plot(ps, [100 * t["efficiency"] for t in ts], "-o", color=series_colors[i], lw=2,
                    ms=7, label="n = {:,} rows".format(size))
    if cp:
        ax.plot(cp, [100 * t["efficiency"] for t in ct], "-s", color=series_colors[2], lw=2,
                ms=7, label="n = {:,}, {} machines".format(big, ct[0]["machines"]))
    ax.set_xticks(all_p)
    ax.set_ylim(bottom=0)
    finish(ax, fig, "plots/b_efficiency_vs_processes.png", "(b) Parallel efficiency vs. processes",
           "Efficiency  S / p  (%)")

    # (c) strong vs weak scaling (both as efficiency, same axis)
    fig, ax = plt.subplots(figsize=(7, 4.5))
    ax.axhline(100, ls="--", color=ideal_color, lw=1.5, label="Ideal (100%)")
    ps, ts = strong_series(big)
    if ps:
        ax.plot(ps, [100 * t["efficiency"] for t in ts], "-o", color=series_colors[0], lw=2, ms=7,
                label="Strong: fixed n = {:,}  (T_serial / (p·T_p))".format(big))
    weak = sorted((t["procs"], t) for t in table if "weak" in t["kinds"] and t["weak_eff"])
    if weak:
        ax.plot([p for p, _ in weak], [100 * t["weak_eff"] for _, t in weak], "-o",
                color=series_colors[1], lw=2, ms=7,
                label="Weak: {:,} rows per process  (T(n0,1) / T(p·n0,p))".format(n0))
    ax.set_xticks(all_p)
    ax.set_ylim(bottom=0)
    finish(ax, fig, "plots/c_strong_vs_weak_scaling.png",
           "(c) Strong vs. weak scaling efficiency",
           "Efficiency (%)")

    # (d) extra: computation vs communication at the strong-scaling size
    if ps:
        fig, ax = plt.subplots(figsize=(7, 4.5))
        x = list(range(len(ps)))
        comp = [t["comp_avg"] for t in ts]
        other = [max(t["time_parallel"] - t["comp_avg"], 0) for t in ts]
        ax.bar(x, comp, width=0.6, color=series_colors[0], label="Computation (avg per rank)",
               edgecolor="white", linewidth=2)
        ax.bar(x, other, width=0.6, bottom=comp, color=series_colors[1],
               label="Communication + waiting", edgecolor="white", linewidth=2)
        ax.set_xticks(x)
        ax.set_xticklabels([str(p) for p in ps])
        ax.grid(axis="x", visible=False)
        finish(ax, fig, "plots/d_time_breakdown.png",
               "(d) Where the time goes, n = {:,}".format(big), "Time per run (s)")

    # (e) extra: parallel overhead T_o = p*T_p - T_s at the strong-scaling size
    if ps:
        fig, ax = plt.subplots(figsize=(7, 4.5))
        ov = [t["ov_tot"] for t in ts]
        ax.plot(ps, ov, "-o", color=series_colors[0], lw=2, ms=7,
                label="n = {:,}: T_o = p·T_parallel − T_serial".format(big))
        ax.axhline(0, color=ideal_color, lw=1)
        for p_, v, t in zip(ps, ov, ts):
            if t["oversubscribed"]:
                ax.annotate("oversubscribed", (p_, v), textcoords="offset points", xytext=(0, 8),
                            ha="center", fontsize=8, color=text2)
        ax.set_xticks(ps)
        finish(ax, fig, "plots/e_overhead.png",
               "(e) Parallel overhead vs. processes, n = {:,}".format(big),
               "Total overhead T_o (s)")


if __name__ == "__main__":
    main()
