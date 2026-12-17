
#include <stdio.h>
#include <stdlib.h>

#define MAX_POINTS 20000
#define DIM 5

int read_data(const char *filename, double data[MAX_POINTS][DIM]) {

    FILE *file = fopen(filename, "r");

    if (file == NULL) {
        printf("Error: Could not open file %s\n", filename);
        return -1;
    }

    char line[1024];

    // Skip the CSV header
    fgets(line, sizeof(line), file);

    int count = 0;

    while (fgets(line, sizeof(line), file) != NULL) {

        if (count >= MAX_POINTS) {
            printf("Error: Dataset exceeds maximum capacity.\n");
            fclose(file);
            return -1;
        }

        int result = sscanf(
            line,
            "%lf,%lf,%lf,%lf,%lf",
            &data[count][0],
            &data[count][1],
            &data[count][2],
            &data[count][3],
            &data[count][4]
        );

        if (result != DIM) {
            printf("Error reading row %d\n", count + 1);
            fclose(file);
            return -1;
        }

        count++;
    }

    fclose(file);

    return count;
}

int main(void) {

    static double data[MAX_POINTS][DIM];

    int n = read_data("data/features.csv", data);

    if (n == -1) {
        return 1;
    }

    printf("Successfully loaded %d observations.\n", n);

    printf("\nFirst observation:\n");

    for (int j = 0; j < DIM; j++) {
        printf("%.4f ", data[0][j]);
    }

    printf("\n");

    printf("\nLast observation:\n");

    for (int j = 0; j < DIM; j++) {
        printf("%.4f ", data[n - 1][j]);
    }

    printf("\n");

    return 0;
}
