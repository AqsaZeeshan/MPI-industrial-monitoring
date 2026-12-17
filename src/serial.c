/*
 * serial.c
 *
 * Serial K-means baseline (the ground truth for the correctness check) for the industrial machine condition monitoring
 * project. Reads the standardized features produced by scripts/preprocess.py,
 * clusters them with Lloyd's algorithm, and writes the cluster assignments
 * and final centroids to CSV files.
 *
 * Build:   make serial            (or: cc -O2 -std=c99 -o bin/serial src/serial.c -lm)
 * Run:     ./bin/serial [features.csv] [K] [max_iter] [tolerance] [output_prefix]
 * Default: ./bin/serial data/features.csv 3 300 1e-6 outputs/serial
 *
 * Writes <output_prefix>_centroids.csv and <output_prefix>_assignments.csv.
 * src/parallel.c reads these two files to check its own result.
 *
 * Design choices (the MPI version should use the same ones so results match):
 *   - Distance:        squared Euclidean distance (no sqrt needed to find the nearest centroid).
 *   - Initialization:  deterministic. Centroid k starts at observation k * n / K.
 *                      This avoids rand(), which gives different numbers on macOS and Linux.
 *   - Convergence:     stop when no observation changes cluster, OR when the largest
 *                      centroid movement (squared) is below the tolerance, OR at max_iter.
 *   - Empty clusters:  an empty cluster's centroid is moved to the observation that is
 *                      farthest from its own centroid, so K clusters are always kept.
 *   - Timing:          only the clustering is timed; file reading and writing are
 *                      reported separately, as the project brief requires.
 */

#define _POSIX_C_SOURCE 200112L /* 200112L or later is needed for snprintf on macOS */

#include <float.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define DIM 5 /* air temp, process temp, rotational speed, torque, tool wear */

/* ------------------------------------------------------------------ */
/* Timing                                                              */
/* ------------------------------------------------------------------ */

static double now_seconds(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}

/* ------------------------------------------------------------------ */
/* Data loading                                                        */
/* ------------------------------------------------------------------ */

/*
 * Reads a CSV file with one header row and DIM comma-separated numbers per row.
 * The array grows as needed, so any dataset size works (10k up to 1M+ rows).
 * Data is stored row by row: observation i, feature j is data[i * DIM + j].
 * Returns the number of observations, or -1 on error.
 */
static int read_data(const char *filename, double **data_out) {
    FILE *file = fopen(filename, "r");
    if (file == NULL) {
        fprintf(stderr, "Error: could not open file %s\n", filename);
        return -1;
    }

    char line[1024];

    /* Skip the CSV header */
    if (fgets(line, sizeof(line), file) == NULL) {
        fprintf(stderr, "Error: file %s is empty\n", filename);
        fclose(file);
        return -1;
    }

    int capacity = 16384;
    int count = 0;
    double *data = malloc((size_t)capacity * DIM * sizeof(double));
    if (data == NULL) {
        fprintf(stderr, "Error: out of memory\n");
        fclose(file);
        return -1;
    }

    while (fgets(line, sizeof(line), file) != NULL) {
        if (line[0] == '\n' || line[0] == '\r' || line[0] == '\0') {
            continue; /* ignore blank lines, e.g. at the end of the file */
        }

        if (count == capacity) {
            capacity *= 2;
            double *bigger = realloc(data, (size_t)capacity * DIM * sizeof(double));
            if (bigger == NULL) {
                fprintf(stderr, "Error: out of memory\n");
                free(data);
                fclose(file);
                return -1;
            }
            data = bigger;
        }

        double *row = &data[(size_t)count * DIM];
        int result = sscanf(line, "%lf,%lf,%lf,%lf,%lf",
                            &row[0], &row[1], &row[2], &row[3], &row[4]);
        if (result != DIM) {
            fprintf(stderr, "Error reading data row %d\n", count + 1);
            free(data);
            fclose(file);
            return -1;
        }
        count++;
    }

    fclose(file);
    *data_out = data;
    return count;
}

/* ------------------------------------------------------------------ */
/* K-means building blocks                                             */
/* ------------------------------------------------------------------ */

/* Squared Euclidean distance between two DIM-dimensional points. */
static double squared_distance(const double *a, const double *b) {
    double sum = 0.0;
    for (int j = 0; j < DIM; j++) {
        double diff = a[j] - b[j];
        sum += diff * diff;
    }
    return sum;
}

/* Centroid k starts at observation k * n / K (evenly spread through the file). */
static void init_centroids(const double *data, int n, int k, double *centroids) {
    for (int c = 0; c < k; c++) {
        long index = (long)c * n / k;
        memcpy(&centroids[c * DIM], &data[index * DIM], DIM * sizeof(double));
    }
}

/* Index of the centroid closest to `point`. Also returns that squared distance. */
static int nearest_centroid(const double *point, const double *centroids, int k,
                            double *best_dist_out) {
    int best = 0;
    double best_dist = DBL_MAX;
    for (int c = 0; c < k; c++) {
        double d = squared_distance(point, &centroids[c * DIM]);
        if (d < best_dist) { /* strict '<' : ties go to the lower cluster index */
            best_dist = d;
            best = c;
        }
    }
    if (best_dist_out != NULL) {
        *best_dist_out = best_dist;
    }
    return best;
}

/*
 * Assignment step: give every observation its nearest centroid.
 * Also accumulates per-cluster feature sums and counts for the update step
 * (this is exactly the "local sums and counts" the MPI version will Allreduce).
 * Returns how many observations changed cluster.
 */
static int assign_points(const double *data, int n, const double *centroids, int k,
                         int *assignment, double *sums, int *counts) {
    memset(sums, 0, (size_t)k * DIM * sizeof(double));
    memset(counts, 0, (size_t)k * sizeof(int));

    int changed = 0;
    for (int i = 0; i < n; i++) {
        const double *point = &data[(size_t)i * DIM];
        int c = nearest_centroid(point, centroids, k, NULL);

        if (assignment[i] != c) {
            assignment[i] = c;
            changed++;
        }

        counts[c]++;
        for (int j = 0; j < DIM; j++) {
            sums[c * DIM + j] += point[j];
        }
    }
    return changed;
}

/*
 * Empty-cluster handling: move the centroid of an empty cluster to the
 * observation that is currently farthest from its own centroid. That
 * observation is then moved into the empty cluster, so sums/counts stay valid.
 */
static void fix_empty_clusters(const double *data, int n, double *centroids, int k,
                               int *assignment, double *sums, int *counts) {
    for (int c = 0; c < k; c++) {
        if (counts[c] > 0) {
            continue;
        }

        int far_index = -1;
        double far_dist = -1.0;
        for (int i = 0; i < n; i++) {
            int owner = assignment[i];
            if (counts[owner] <= 1) {
                continue; /* do not empty another cluster */
            }
            double d = squared_distance(&data[(size_t)i * DIM], &centroids[owner * DIM]);
            if (d > far_dist) {
                far_dist = d;
                far_index = i;
            }
        }
        if (far_index < 0) {
            continue; /* fewer distinct points than clusters; nothing to do */
        }

        const double *point = &data[(size_t)far_index * DIM];
        int old = assignment[far_index];

        printf("  Cluster %d was empty: re-seeded with observation %d\n", c, far_index);

        counts[old]--;
        counts[c] = 1;
        for (int j = 0; j < DIM; j++) {
            sums[old * DIM + j] -= point[j];
            sums[c * DIM + j] = point[j];
            centroids[c * DIM + j] = point[j];
        }
        assignment[far_index] = c;
    }
}

/*
 * Update step: each centroid becomes the mean of its observations.
 * Returns the largest squared movement of any centroid.
 */
static double update_centroids(double *centroids, int k, const double *sums,
                               const int *counts) {
    double max_shift = 0.0;
    for (int c = 0; c < k; c++) {
        if (counts[c] == 0) {
            continue; /* only possible if there are fewer points than clusters */
        }
        double new_centroid[DIM];
        for (int j = 0; j < DIM; j++) {
            new_centroid[j] = sums[c * DIM + j] / counts[c];
        }
        double shift = squared_distance(new_centroid, &centroids[c * DIM]);
        if (shift > max_shift) {
            max_shift = shift;
        }
        memcpy(&centroids[c * DIM], new_centroid, DIM * sizeof(double));
    }
    return max_shift;
}

/* Within-Cluster Sum of Squares for the given assignment and centroids. */
static double compute_wcss(const double *data, int n, const double *centroids,
                           const int *assignment) {
    double wcss = 0.0;
    for (int i = 0; i < n; i++) {
        wcss += squared_distance(&data[(size_t)i * DIM], &centroids[assignment[i] * DIM]);
    }
    return wcss;
}

/* ------------------------------------------------------------------ */
/* Output                                                              */
/* ------------------------------------------------------------------ */

static int save_assignments(const char *filename, const int *assignment, int n) {
    FILE *file = fopen(filename, "w");
    if (file == NULL) {
        fprintf(stderr, "Error: could not write %s\n", filename);
        return -1;
    }
    fprintf(file, "cluster\n");
    for (int i = 0; i < n; i++) {
        fprintf(file, "%d\n", assignment[i]);
    }
    fclose(file);
    return 0;
}

static int save_centroids(const char *filename, const double *centroids, int k,
                          const int *counts) {
    FILE *file = fopen(filename, "w");
    if (file == NULL) {
        fprintf(stderr, "Error: could not write %s\n", filename);
        return -1;
    }
    fprintf(file, "cluster,size,x0,x1,x2,x3,x4\n");
    for (int c = 0; c < k; c++) {
        fprintf(file, "%d,%d", c, counts[c]);
        for (int j = 0; j < DIM; j++) {
            fprintf(file, ",%.10f", centroids[c * DIM + j]);
        }
        fprintf(file, "\n");
    }
    fclose(file);
    return 0;
}

/* ------------------------------------------------------------------ */
/* Main                                                                */
/* ------------------------------------------------------------------ */

int main(int argc, char *argv[]) {
    const char *input_file = (argc > 1) ? argv[1] : "data/features.csv";
    int k = (argc > 2) ? atoi(argv[2]) : 3;
    int max_iter = (argc > 3) ? atoi(argv[3]) : 300;
    double tolerance = (argc > 4) ? atof(argv[4]) : 1e-6;
    const char *output_prefix = (argc > 5) ? argv[5] : "outputs/serial";

    if (k < 1 || max_iter < 1 || tolerance < 0.0) {
        fprintf(stderr, "Usage: %s [features.csv] [K>=1] [max_iter>=1] [tolerance>=0] [output_prefix]\n",
                argv[0]);
        return 1;
    }

    /* ---- Load data ---- */
    double t_read_start = now_seconds();
    double *data = NULL;
    int n = read_data(input_file, &data);
    if (n < 0) {
        return 1;
    }
    double t_read = now_seconds() - t_read_start;

    if (n < k) {
        fprintf(stderr, "Error: %d observations but K = %d\n", n, k);
        free(data);
        return 1;
    }

    printf("Serial K-means\n");
    printf("  Input:          %s\n", input_file);
    printf("  Observations:   %d\n", n);
    printf("  Features:       %d\n", DIM);
    printf("  K:              %d\n", k);
    printf("  Max iterations: %d\n", max_iter);
    printf("  Tolerance:      %g\n\n", tolerance);

    double *centroids = malloc((size_t)k * DIM * sizeof(double));
    double *sums = malloc((size_t)k * DIM * sizeof(double));
    int *counts = malloc((size_t)k * sizeof(int));
    int *assignment = malloc((size_t)n * sizeof(int));
    if (centroids == NULL || sums == NULL || counts == NULL || assignment == NULL) {
        fprintf(stderr, "Error: out of memory\n");
        return 1;
    }
    for (int i = 0; i < n; i++) {
        assignment[i] = -1; /* nobody is assigned yet */
    }

    /* ---- Cluster (timed) ---- */
    double t_start = now_seconds();

    init_centroids(data, n, k, centroids);

    printf("Initial centroids (observation k*n/K):\n");
    for (int c = 0; c < k; c++) {
        printf("  C%d:", c);
        for (int j = 0; j < DIM; j++) {
            printf(" %8.4f", centroids[c * DIM + j]);
        }
        printf("\n");
    }
    printf("\n");

    int iter = 0;
    int converged = 0;
    const char *reason = "reached max iterations";

    while (iter < max_iter) {
        iter++;

        int changed = assign_points(data, n, centroids, k, assignment, sums, counts);
        fix_empty_clusters(data, n, centroids, k, assignment, sums, counts);
        double max_shift = update_centroids(centroids, k, sums, counts);

        printf("  Iteration %3d: %6d points changed, max centroid shift^2 = %.3e\n",
               iter, changed, max_shift);

        if (changed == 0) {
            converged = 1;
            reason = "no assignments changed";
            break;
        }
        if (max_shift < tolerance) {
            converged = 1;
            reason = "centroid shift below tolerance";
            break;
        }
    }

    /*
     * Final assignment against the final centroids, so the saved assignments,
     * cluster sizes and WCSS all describe the same centroids.
     */
    assign_points(data, n, centroids, k, assignment, sums, counts);
    double wcss = compute_wcss(data, n, centroids, assignment);

    double t_cluster = now_seconds() - t_start;

    /* ---- Report ---- */
    printf("\n%s after %d iteration(s) (%s)\n", converged ? "Converged" : "Stopped", iter, reason);
    printf("WCSS: %.6f\n\n", wcss);

    printf("Final centroids (standardized units):\n");
    printf("  %-8s %7s %9s %9s %9s %9s %9s\n", "Cluster", "Size", "AirTemp", "ProcTemp", "RPM",
           "Torque", "ToolWear");
    for (int c = 0; c < k; c++) {
        printf("  %-8d %7d", c, counts[c]);
        for (int j = 0; j < DIM; j++) {
            printf(" %9.4f", centroids[c * DIM + j]);
        }
        printf("\n");
    }

    printf("\nTiming:\n");
    printf("  Read data:  %.6f s\n", t_read);
    printf("  Clustering: %.6f s\n", t_cluster);

    /* ---- Save results ---- */
    char path[1024];
    snprintf(path, sizeof(path), "%s_assignments.csv", output_prefix);
    int ok = save_assignments(path, assignment, n) == 0;
    if (ok) printf("\nSaved assignments to %s\n", path);

    snprintf(path, sizeof(path), "%s_centroids.csv", output_prefix);
    ok = save_centroids(path, centroids, k, counts) == 0 && ok;
    if (ok) printf("Saved centroids to %s\n", path);

    /* One machine-readable line for run.sh (grep '^TIMING'). */
    printf("\nTIMING,serial,n=%d,k=%d,iterations=%d,wcss=%.6f,time=%.6f\n", n, k, iter, wcss,
           t_cluster);

    free(data);
    free(centroids);
    free(sums);
    free(counts);
    free(assignment);
    return ok ? 0 : 1;
}
