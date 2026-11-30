import csv
import math
from pathlib import Path

INPUT_FILE = Path("data/ai4i2020.csv")
FEATURES_FILE = Path("data/features.csv")
LABELS_FILE = Path("data/labels.csv")

FEATURE_COLUMNS = [
    "Air temperature [K]",
    "Process temperature [K]",
    "Rotational speed [rpm]",
    "Torque [Nm]",
    "Tool wear [min]"
]

LABEL_COLUMNS = [
    "Machine failure",
    "TWF",
    "HDF",
    "PWF",
    "OSF",
    "RNF"
]


def main():
    # Read original dataset
    with INPUT_FILE.open("r", newline="") as file:
        reader = csv.DictReader(file)
        rows = list(reader)

    print(f"Loaded {len(rows)} records.")

    # Extract sensor features and labels separately
    features = [
        [float(row[column]) for column in FEATURE_COLUMNS]
        for row in rows
    ]

    labels = [
        [int(row[column]) for column in LABEL_COLUMNS]
        for row in rows
    ]

    # Calculate mean and population standard deviation
    number_of_rows = len(features)
    number_of_features = len(FEATURE_COLUMNS)

    means = []
    stds = []

    for j in range(number_of_features):
        values = [row[j] for row in features]

        mean = sum(values) / number_of_rows

        variance = sum(
            (value - mean) ** 2 for value in values
        ) / number_of_rows

        std = math.sqrt(variance)

        if std == 0:
            raise ValueError(
                f"Feature {FEATURE_COLUMNS[j]} has zero variance."
            )

        means.append(mean)
        stds.append(std)

    # Z-score standardization
    normalized = []

    for row in features:
        normalized_row = [
            (row[j] - means[j]) / stds[j]
            for j in range(number_of_features)
        ]
        normalized.append(normalized_row)

    # Save standardized sensor features
    with FEATURES_FILE.open("w", newline="") as file:
        writer = csv.writer(file)
        writer.writerow([f"x{i}" for i in range(number_of_features)])
        writer.writerows(normalized)

    # Save failure labels separately
    with LABELS_FILE.open("w", newline="") as file:
        writer = csv.writer(file)
        writer.writerow(LABEL_COLUMNS)
        writer.writerows(labels)

    print("\nPreprocessing complete!")
    print(f"Features saved to: {FEATURES_FILE}")
    print(f"Labels saved to: {LABELS_FILE}")

    print("\nFeature statistics:")
    for name, mean, std in zip(FEATURE_COLUMNS, means, stds):
        print(f"{name}: mean={mean:.4f}, std={std:.4f}")


if __name__ == "__main__":
    main()
