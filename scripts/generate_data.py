"""
Generate larger benchmark datasets from data/features.csv.

The AI4I dataset has only 10,000 rows, which is too small to show the benefit
of MPI (communication overhead dominates). For the scaling experiments we
build bigger datasets by resampling the real standardized rows and adding a
little Gaussian noise (standard deviation 0.01), so the data keeps the same
cluster structure. These files are used ONLY for timing; the cluster analysis
uses the real 10,000 rows.

Usage:  python3 scripts/generate_data.py <input.csv> <rows> <output.csv> [seed]
Uses only the Python standard library.
"""

import csv
import random
import sys


def main():
    if len(sys.argv) < 4:
        print(__doc__)
        sys.exit(1)

    input_path = sys.argv[1]
    rows = int(sys.argv[2])
    output_path = sys.argv[3]
    seed = int(sys.argv[4]) if len(sys.argv) > 4 else 2026

    with open(input_path, newline="") as f:
        reader = csv.reader(f)
        header = next(reader)
        base = [[float(v) for v in row] for row in reader if row]

    rng = random.Random(seed)  # fixed seed: the same file every time
    with open(output_path, "w") as out:
        out.write(",".join(header) + "\n")
        lines = []
        for i in range(rows):
            row = base[rng.randrange(len(base))]
            lines.append(",".join("%.6f" % (v + rng.gauss(0.0, 0.01)) for v in row))
            if len(lines) == 100000:
                out.write("\n".join(lines) + "\n")
                lines = []
        if lines:
            out.write("\n".join(lines) + "\n")

    print("Wrote %d rows to %s" % (rows, output_path))


if __name__ == "__main__":
    main()
