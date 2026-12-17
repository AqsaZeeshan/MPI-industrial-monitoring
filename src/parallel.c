/*
 * parallel.c
 *
 * MPI-parallel K-means for the industrial machine condition monitoring project.
 * It is a parallel version of src/serial.c and makes the same design
 * choices, so with the same input it gives the same clusters:
 *
 *   - Distance:        squared Euclidean distance.
 *   - Initialization:  centroid k starts at observation k * n / K.
 *   - Convergence:     stop when no observation changes cluster, OR when the largest
 *                      squared centroid movement is below the tolerance, OR at max_iter.
 *   - Empty clusters:  an empty cluster's centroid moves to the observation that is
 *                      farthest from its own centroid (searched over ALL ranks).
 *
 * Parallel strategy (data parallelism):
 *   1. Rank 0 reads the CSV file and broadcasts n.
 *   2. The rows are split into nearly equal blocks with MPI_Scatterv
 *      (works when n is not divisible by the number of processes).
 *   3. Rank 0 builds the initial centroids and broadcasts them.
 *   4. Each iteration, every rank assigns only its own rows and builds local
 *      per-cluster sums and counts. MPI_Allreduce adds these up, so every rank
 *      then holds the global sums/counts and computes the same new centroids.
 *   5. After the loop, a final assignment pass is done, WCSS is combined with
 *      MPI_Reduce and the assignments are collected on rank 0 with MPI_Gatherv.
 *   6. Built-in correctness check: rank 0 reads the serial program's output
 *      (<serial_prefix>_centroids.csv and _assignments.csv) and compares it
 *      element by element: every centroid coordinate within 1e-6, every
 *      cluster label identical. It prints RESULT: MATCH or RESULT: MISMATCH.
 *
 * Build:   make parallel         (or: mpicc -O2 -std=c99 -o bin/parallel src/parallel.c -lm)
 * Run:     mpirun -np P ./bin/parallel [features.csv] [K] [max_iter] [tolerance]
 *                                      [output_prefix] [serial_prefix]
 * Default: mpirun -np 4 ./bin/parallel data/features.csv 3 300 1e-6 outputs/parallel outputs/serial
 *
 * Run ./bin/serial with the same arguments first, so the serial reference exists.
 */

#include <float.h>
#include <mpi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define DIM 5 /* air temp, process temp, rotational speed, torque, tool wear */
#define CHECK_TOLERANCE 1e-6 /* allowed difference per centroid coordinate */

/* ------------------------------------------------------------------ */
/* Data loading (identical to read_data in kmeans_serial.c)            */
/* ------------------------------------------------------------------ */

/*
 * Reads a CSV file with one header row and DIM comma-separated numbers per row.
 * The array grows as needed, so any dataset size works (10k up to 1M+ rows).
 * Data is stored row by row: observation i, feature j is data[i * DIM + j].
 * Returns the number of observations, or -1 on error.
 * Only rank 0 calls this function.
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
/* K-means building blocks (same as the serial code)                   */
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

/* Centroid k starts at observation k * n / K. Called on rank 0 with the full data. */
static void init_centroids(const double *data, int n, int k, double *centroids) {
    for (int c = 0; c < k; c++) {
        long index = (long)c * n / k;
        memcpy(&centroids[c * DIM], &data[index * DIM], DIM * sizeof(double));
    }
}

/* Index of the centroid closest to `point` (ties go to the lower cluster index). */
static int nearest_centroid(const double *point, const double *centroids, int k) {
    int best = 0;
    double best_dist = DBL_MAX;
    for (int c = 0; c < k; c++) {
        double d = squared_distance(point, &centroids[c * DIM]);
        if (d < best_dist) {
            best_dist = d;
            best = c;
        }
    }
    return best;
}

/*
 * Local assignment step: give each of THIS rank's rows its nearest centroid
 * and accumulate local per-cluster sums and counts.
 * Returns how many of this rank's rows changed cluster.
 */
static int assign_local(const double *local_data, int local_n, const double *centroids,
                        int k, int *local_assignment, double *local_sums,
                        int *local_counts) {
    memset(local_sums, 0, (size_t)k * DIM * sizeof(double));
    memset(local_counts, 0, (size_t)k * sizeof(int));

    int changed = 0;
    for (int i = 0; i < local_n; i++) {
        const double *point = &local_data[(size_t)i * DIM];
        int c = nearest_centroid(point, centroids, k);

        if (local_assignment[i] != c) {
            local_assignment[i] = c;
            changed++;
        }

        local_counts[c]++;
        for (int j = 0; j < DIM; j++) {
            local_sums[c * DIM + j] += point[j];
        }
    }
    return changed;
}

/*
 * Parallel empty-cluster handling. Same rule as the serial code: move the
 * centroid of an empty cluster to the observation that is farthest from its
 * own centroid, skipping observations whose cluster has only one member.
 *
 * `sums` and `counts` are the GLOBAL values (after Allreduce), identical on
 * every rank, so every rank makes the same decisions.
 *
 * Each rank finds its own farthest row; MPI_Allreduce with MPI_MAXLOC then
 * picks the global maximum. The location is the GLOBAL row index, and MAXLOC
 * picks the lowest index when distances tie, exactly like the serial loop
 * (which only replaces the best on a strictly larger distance).
 */
static void fix_empty_clusters_mpi(const double *local_data, int local_n, int first_row,
                                   const int *row_counts, const int *row_displs,
                                   int nprocs, int rank, double *centroids, int k,
                                   int *local_assignment, double *sums, int *counts) {
    for (int c = 0; c < k; c++) {
        if (counts[c] > 0) {
            continue;
        }

        /* Local search for the farthest eligible row. */
        struct {
            double dist;
            int index; /* global row index */
        } local_far = {-1.0, -1}, global_far;

        for (int i = 0; i < local_n; i++) {
            int owner = local_assignment[i];
            if (counts[owner] <= 1) {
                continue; /* do not empty another cluster */
            }
            double d = squared_distance(&local_data[(size_t)i * DIM], &centroids[owner * DIM]);
            if (d > local_far.dist) {
                local_far.dist = d;
                local_far.index = first_row + i;
            }
        }

        /* Global farthest row (ties -> lowest global index). */
        MPI_Allreduce(&local_far, &global_far, 1, MPI_DOUBLE_INT, MPI_MAXLOC, MPI_COMM_WORLD);

        if (global_far.index < 0) {
            continue; /* fewer distinct points than clusters; nothing to do */
        }

        /* Which rank owns that row? */
        int owner_rank = 0;
        for (int p = 0; p < nprocs; p++) {
            if (global_far.index >= row_displs[p] &&
                global_far.index < row_displs[p] + row_counts[p]) {
                owner_rank = p;
                break;
            }
        }

        /* The owner sends the point's coordinates and its old cluster to everyone. */
        double point[DIM + 1]; /* DIM coordinates + old cluster (stored as a double) */
        if (rank == owner_rank) {
            int li = global_far.index - first_row;
            memcpy(point, &local_data[(size_t)li * DIM], DIM * sizeof(double));
            point[DIM] = (double)local_assignment[li];
            local_assignment[li] = c; /* move the row into the empty cluster */
        }
        MPI_Bcast(point, DIM + 1, MPI_DOUBLE, owner_rank, MPI_COMM_WORLD);
        int old = (int)point[DIM];

        if (rank == 0) {
            printf("  Cluster %d was empty: re-seeded with observation %d\n", c,
                   global_far.index);
        }

        /* Every rank applies the same update to its copy of the global sums/counts. */
        counts[old]--;
        counts[c] = 1;
        for (int j = 0; j < DIM; j++) {
            sums[old * DIM + j] -= point[j];
            sums[c * DIM + j] = point[j];
            centroids[c * DIM + j] = point[j];
        }
    }
}

/*
 * Update step: each centroid becomes the mean of its observations.
 * Uses the global sums/counts, so every rank computes the same centroids.
 * Returns the largest squared movement of any centroid.
 */
static double update_centroids(double *centroids, int k, const double *sums,
                               const int *counts) {
    double max_shift = 0.0;
    for (int c = 0; c < k; c++) {
        if (counts[c] == 0) {
            continue;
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

/* ------------------------------------------------------------------ */
/* Output (same formats as the serial code)                            */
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
/* Built-in correctness check against the serial baseline (rank 0)     */
/* ------------------------------------------------------------------ */

/*
 * Compares this run's centroids, cluster sizes and labels with the files the
 * serial program wrote. Returns 1 for MATCH, 0 for MISMATCH, -1 if the serial
 * files could not be read. Prints the reason for any mismatch.
 */
static int check_against_serial(const char *serial_prefix, const double *centroids,
                                const int *counts, int k, const int *assignment, int n) {
    char path[1024];
    char line[1024];

    /* --- Centroids: "cluster,size,x0,x1,x2,x3,x4" --- */
    snprintf(path, sizeof(path), "%s_centroids.csv", serial_prefix);
    FILE *file = fopen(path, "r");
    if (file == NULL) {
        printf("Correctness check: cannot open %s (run bin/serial first)\n", path);
        return -1;
    }
    if (fgets(line, sizeof(line), file) == NULL) { /* header */
        fclose(file);
        return -1;
    }

    int match = 1;
    double max_diff = 0.0;
    int rows = 0;
    while (fgets(line, sizeof(line), file) != NULL && rows < k) {
        int c, size;
        double v[DIM];
        if (sscanf(line, "%d,%d,%lf,%lf,%lf,%lf,%lf", &c, &size, &v[0], &v[1], &v[2], &v[3],
                   &v[4]) != DIM + 2 || c != rows) {
            printf("Correctness check: bad line in %s\n", path);
            fclose(file);
            return -1;
        }
        if (size != counts[c]) {
            printf("  Cluster %d size: serial %d, parallel %d\n", c, size, counts[c]);
            match = 0;
        }
        for (int j = 0; j < DIM; j++) {
            double diff = v[j] - centroids[c * DIM + j];
            if (diff < 0) diff = -diff;
            if (diff > max_diff) max_diff = diff;
            if (diff > CHECK_TOLERANCE) {
                printf("  Centroid %d feature %d: serial %.10f, parallel %.10f\n", c, j, v[j],
                       centroids[c * DIM + j]);
                match = 0;
            }
        }
        rows++;
    }
    fclose(file);
    if (rows != k) {
        printf("  Serial file has %d centroids, parallel has %d\n", rows, k);
        match = 0;
    }

    /* --- Labels: header "cluster", then one label per observation --- */
    snprintf(path, sizeof(path), "%s_assignments.csv", serial_prefix);
    file = fopen(path, "r");
    if (file == NULL) {
        printf("Correctness check: cannot open %s (run bin/serial first)\n", path);
        return -1;
    }
    if (fgets(line, sizeof(line), file) == NULL) {
        fclose(file);
        return -1;
    }
    int checked = 0;
    int different = 0;
    while (fgets(line, sizeof(line), file) != NULL && checked < n) {
        if (atoi(line) != assignment[checked]) {
            different++;
        }
        checked++;
    }
    fclose(file);
    if (checked != n) {
        printf("  Serial file has %d labels, parallel has %d\n", checked, n);
        match = 0;
    }
    if (different > 0) {
        printf("  %d of %d labels differ\n", different, n);
        match = 0;
    }

    printf("Correctness check vs %s: %d centroids (max |diff| = %.3e, tolerance %.0e), "
           "%d labels compared, %d differ\n",
           serial_prefix, k, max_diff, CHECK_TOLERANCE, checked, different);
    return match;
}

/* ------------------------------------------------------------------ */
/* Main                                                                */
/* ------------------------------------------------------------------ */

int main(int argc, char *argv[]) {
    MPI_Init(&argc, &argv);

    int rank, nprocs;
    MPI_Comm_rank(MPI_COMM_WORLD, &rank);
    MPI_Comm_size(MPI_COMM_WORLD, &nprocs);

    /*
     * Record which machine each rank runs on. Rank 0 prints the list and counts
     * the distinct hosts, which is the "machines" column in results.csv and
     * the evidence for a multi-machine run.
     */
    char host[MPI_MAX_PROCESSOR_NAME];
    int host_len = 0;
    memset(host, 0, sizeof(host));
    MPI_Get_processor_name(host, &host_len);
    char *all_hosts = NULL;
    if (rank == 0) {
        all_hosts = calloc((size_t)nprocs, MPI_MAX_PROCESSOR_NAME);
    }
    MPI_Gather(host, MPI_MAX_PROCESSOR_NAME, MPI_CHAR, all_hosts, MPI_MAX_PROCESSOR_NAME,
               MPI_CHAR, 0, MPI_COMM_WORLD);
    int machines = 1;
    if (rank == 0) {
        machines = 0;
        for (int p = 0; p < nprocs; p++) {
            int seen = 0;
            for (int q = 0; q < p; q++) {
                if (strcmp(&all_hosts[p * MPI_MAX_PROCESSOR_NAME],
                           &all_hosts[q * MPI_MAX_PROCESSOR_NAME]) == 0) {
                    seen = 1;
                    break;
                }
            }
            if (!seen) machines++;
        }
    }

    /* Same command-line arguments as the serial program (every rank parses them). */
    const char *input_file = (argc > 1) ? argv[1] : "data/features.csv";
    int k = (argc > 2) ? atoi(argv[2]) : 3;
    int max_iter = (argc > 3) ? atoi(argv[3]) : 300;
    double tolerance = (argc > 4) ? atof(argv[4]) : 1e-6;
    const char *output_prefix = (argc > 5) ? argv[5] : "outputs/parallel";
    const char *serial_prefix = (argc > 6) ? argv[6] : "outputs/serial";

    if (k < 1 || max_iter < 1 || tolerance < 0.0) {
        if (rank == 0) {
            fprintf(stderr,
                    "Usage: mpirun -np P %s [features.csv] [K>=1] [max_iter>=1] [tolerance>=0] "
                    "[output_prefix] [serial_prefix]\n",
                    argv[0]);
        }
        MPI_Finalize();
        return 1;
    }

    /* ---- Load data on rank 0 (not timed) ---- */
    double *data = NULL; /* full dataset, only on rank 0 */
    int n = 0;
    double t_read = 0.0;
    if (rank == 0) {
        double t_read_start = MPI_Wtime();
        n = read_data(input_file, &data);
        t_read = MPI_Wtime() - t_read_start;
        if (n >= 0 && n < k) {
            fprintf(stderr, "Error: %d observations but K = %d\n", n, k);
            n = -1;
        }
    }

    /* Everyone learns n. A negative n means rank 0 failed, so all ranks stop together. */
    MPI_Bcast(&n, 1, MPI_INT, 0, MPI_COMM_WORLD);
    if (n < 0) {
        free(data);
        MPI_Finalize();
        return 1;
    }

    if (rank == 0) {
        printf("MPI K-means\n");
        printf("  Processes:      %d on %d machine(s)\n", nprocs, machines);
        for (int p = 0; p < nprocs; p++) {
            printf("    rank %d on %s\n", p, &all_hosts[p * MPI_MAX_PROCESSOR_NAME]);
        }
        printf("  Input:          %s\n", input_file);
        printf("  Observations:   %d\n", n);
        printf("  Features:       %d\n", DIM);
        printf("  K:              %d\n", k);
        printf("  Max iterations: %d\n", max_iter);
        printf("  Tolerance:      %g\n\n", tolerance);
    }

    /*
     * Work out how many rows each rank gets. The first (n % nprocs) ranks get
     * one extra row, so the blocks differ by at most one row.
     * row_counts/row_displs are in ROWS (used for Gatherv of assignments and
     * for mapping global row indices to ranks); value_counts/value_displs are
     * the same numbers times DIM, in DOUBLES (used for Scatterv of the data).
     */
    int *row_counts = malloc((size_t)nprocs * sizeof(int));
    int *row_displs = malloc((size_t)nprocs * sizeof(int));
    int *value_counts = malloc((size_t)nprocs * sizeof(int));
    int *value_displs = malloc((size_t)nprocs * sizeof(int));
    if (row_counts == NULL || row_displs == NULL || value_counts == NULL || value_displs == NULL) {
        fprintf(stderr, "Rank %d: out of memory\n", rank);
        MPI_Abort(MPI_COMM_WORLD, 1);
    }
    int base = n / nprocs;
    int extra = n % nprocs;
    int offset = 0;
    for (int p = 0; p < nprocs; p++) {
        row_counts[p] = base + (p < extra ? 1 : 0);
        row_displs[p] = offset;
        value_counts[p] = row_counts[p] * DIM;
        value_displs[p] = row_displs[p] * DIM;
        offset += row_counts[p];
    }
    int local_n = row_counts[rank];
    int first_row = row_displs[rank]; /* global index of this rank's first row */

    /* Per-rank buffers. Allocate at least 1 element so malloc never gets 0. */
    double *local_data = malloc(((size_t)local_n * DIM + 1) * sizeof(double));
    int *local_assignment = malloc(((size_t)local_n + 1) * sizeof(int));
    double *centroids = malloc((size_t)k * DIM * sizeof(double));
    double *local_sums = malloc((size_t)k * DIM * sizeof(double));
    int *local_counts = malloc((size_t)k * sizeof(int));
    double *sums = malloc((size_t)k * DIM * sizeof(double)); /* global */
    int *counts = malloc((size_t)k * sizeof(int));           /* global */
    int *assignment = NULL; /* full assignment array, only on rank 0 */
    if (rank == 0) {
        assignment = malloc((size_t)n * sizeof(int));
    }
    if (local_data == NULL || local_assignment == NULL || centroids == NULL ||
        local_sums == NULL || local_counts == NULL || sums == NULL || counts == NULL ||
        (rank == 0 && assignment == NULL)) {
        fprintf(stderr, "Rank %d: out of memory\n", rank);
        MPI_Abort(MPI_COMM_WORLD, 1);
    }
    for (int i = 0; i < local_n; i++) {
        local_assignment[i] = -1; /* nobody is assigned yet */
    }

    /* ---- Cluster (timed) ---- */
    /*
     * Besides the total time we measure, on every rank:
     *   t_comp = time spent in the local assignment step (pure computation)
     *   t_comm = time spent inside MPI communication calls
     * Time inside a collective includes waiting for slower ranks, so a large
     * t_comm on some ranks also points to load imbalance.
     */
    double t_comp = 0.0, t_comm = 0.0, t0;

    MPI_Barrier(MPI_COMM_WORLD); /* all ranks start the clock together */
    double t_start = MPI_Wtime();

    /* Distribute the rows: rank p receives rows row_displs[p] .. row_displs[p]+row_counts[p]-1. */
    t0 = MPI_Wtime();
    MPI_Scatterv(data, value_counts, value_displs, MPI_DOUBLE,
                 local_data, value_counts[rank], MPI_DOUBLE, 0, MPI_COMM_WORLD);
    t_comm += MPI_Wtime() - t0;

    /* Rank 0 builds the starting centroids from the full data; everyone receives them. */
    if (rank == 0) {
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
    }
    t0 = MPI_Wtime();
    MPI_Bcast(centroids, k * DIM, MPI_DOUBLE, 0, MPI_COMM_WORLD);
    t_comm += MPI_Wtime() - t0;

    int iter = 0;
    int converged = 0;
    const char *reason = "reached max iterations";

    while (iter < max_iter) {
        iter++;

        /* 1. Each rank assigns its own rows and builds local sums/counts. */
        t0 = MPI_Wtime();
        int local_changed = assign_local(local_data, local_n, centroids, k,
                                         local_assignment, local_sums, local_counts);
        t_comp += MPI_Wtime() - t0;

        /* 2. Combine into global sums/counts/changed, available on every rank. */
        int changed = 0;
        t0 = MPI_Wtime();
        MPI_Allreduce(local_sums, sums, k * DIM, MPI_DOUBLE, MPI_SUM, MPI_COMM_WORLD);
        MPI_Allreduce(local_counts, counts, k, MPI_INT, MPI_SUM, MPI_COMM_WORLD);
        MPI_Allreduce(&local_changed, &changed, 1, MPI_INT, MPI_SUM, MPI_COMM_WORLD);
        t_comm += MPI_Wtime() - t0;

        /* 3. Re-seed empty clusters (collective; does nothing if none are empty). */
        fix_empty_clusters_mpi(local_data, local_n, first_row, row_counts, row_displs,
                               nprocs, rank, centroids, k, local_assignment, sums, counts);

        /* 4. Every rank computes the same new centroids from the global values. */
        double max_shift = update_centroids(centroids, k, sums, counts);

        if (rank == 0) {
            printf("  Iteration %3d: %6d points changed, max centroid shift^2 = %.3e\n",
                   iter, changed, max_shift);
        }

        /* 5. Same stopping rules as the serial code. Every rank has the same
         *    `changed` and `max_shift`, so all ranks leave the loop together. */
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
    t0 = MPI_Wtime();
    assign_local(local_data, local_n, centroids, k, local_assignment, local_sums, local_counts);

    double local_wcss = 0.0;
    for (int i = 0; i < local_n; i++) {
        local_wcss += squared_distance(&local_data[(size_t)i * DIM],
                                       &centroids[local_assignment[i] * DIM]);
    }
    t_comp += MPI_Wtime() - t0;

    /* Only rank 0 needs the totals and the full assignment array. */
    double wcss = 0.0;
    t0 = MPI_Wtime();
    MPI_Reduce(&local_wcss, &wcss, 1, MPI_DOUBLE, MPI_SUM, 0, MPI_COMM_WORLD);
    MPI_Reduce(local_counts, counts, k, MPI_INT, MPI_SUM, 0, MPI_COMM_WORLD);
    MPI_Gatherv(local_assignment, local_n, MPI_INT,
                assignment, row_counts, row_displs, MPI_INT, 0, MPI_COMM_WORLD);
    t_comm += MPI_Wtime() - t0;

    double t_cluster = MPI_Wtime() - t_start;

    /* Timing breakdown across ranks (outside the timed region). */
    double comp_max = 0.0, comp_sum = 0.0, comm_max = 0.0, comm_sum = 0.0;
    MPI_Reduce(&t_comp, &comp_max, 1, MPI_DOUBLE, MPI_MAX, 0, MPI_COMM_WORLD);
    MPI_Reduce(&t_comp, &comp_sum, 1, MPI_DOUBLE, MPI_SUM, 0, MPI_COMM_WORLD);
    MPI_Reduce(&t_comm, &comm_max, 1, MPI_DOUBLE, MPI_MAX, 0, MPI_COMM_WORLD);
    MPI_Reduce(&t_comm, &comm_sum, 1, MPI_DOUBLE, MPI_SUM, 0, MPI_COMM_WORLD);
    double comp_avg = comp_sum / nprocs;
    double comm_avg = comm_sum / nprocs;

    /* ---- Report and save (rank 0 only) ---- */
    int ok = 1;
    if (rank == 0) {
        printf("\n%s after %d iteration(s) (%s)\n", converged ? "Converged" : "Stopped", iter,
               reason);
        printf("WCSS: %.6f\n\n", wcss);

        printf("Final centroids (standardized units):\n");
        printf("  %-8s %7s %9s %9s %9s %9s %9s\n", "Cluster", "Size", "AirTemp", "ProcTemp",
               "RPM", "Torque", "ToolWear");
        for (int c = 0; c < k; c++) {
            printf("  %-8d %7d", c, counts[c]);
            for (int j = 0; j < DIM; j++) {
                printf(" %9.4f", centroids[c * DIM + j]);
            }
            printf("\n");
        }

        printf("\nTiming:\n");
        printf("  Read data:  %.6f s (rank 0, not included below)\n", t_read);
        printf("  Clustering: %.6f s (scatter + iterations + final pass + gather)\n", t_cluster);
        printf("    computation   per rank: avg %.6f s, max %.6f s (imbalance max/avg = %.3f)\n",
               comp_avg, comp_max, comp_avg > 0 ? comp_max / comp_avg : 1.0);
        printf("    communication per rank: avg %.6f s, max %.6f s\n", comm_avg, comm_max);

        char path[1024];
        snprintf(path, sizeof(path), "%s_assignments.csv", output_prefix);
        ok = save_assignments(path, assignment, n) == 0;
        if (ok) printf("\nSaved assignments to %s\n", path);

        snprintf(path, sizeof(path), "%s_centroids.csv", output_prefix);
        ok = save_centroids(path, centroids, k, counts) == 0 && ok;
        if (ok) printf("Saved centroids to %s\n", path);

        /* Built-in correctness check against the serial baseline. */
        printf("\n");
        int check = check_against_serial(serial_prefix, centroids, counts, k, assignment, n);
        if (check == 1) {
            printf("RESULT: MATCH\n");
        } else if (check == 0) {
            printf("RESULT: MISMATCH\n");
            ok = 0;
        } else {
            printf("RESULT: NOT CHECKED (serial reference missing)\n");
        }

        /* One machine-readable line for run.sh (grep '^TIMING'). */
        printf("\nTIMING,parallel,procs=%d,machines=%d,n=%d,k=%d,iterations=%d,wcss=%.6f,"
               "time=%.6f,comp_avg=%.6f,comp_max=%.6f,comm_avg=%.6f,comm_max=%.6f,check=%s\n",
               nprocs, machines, n, k, iter, wcss, t_cluster, comp_avg, comp_max, comm_avg,
               comm_max, check == 1 ? "MATCH" : (check == 0 ? "MISMATCH" : "NONE"));
    }

    free(data);
    free(all_hosts);
    free(assignment);
    free(local_data);
    free(local_assignment);
    free(centroids);
    free(local_sums);
    free(local_counts);
    free(sums);
    free(counts);
    free(row_counts);
    free(row_displs);
    free(value_counts);
    free(value_displs);

    MPI_Finalize();
    return ok ? 0 : 1;
}
