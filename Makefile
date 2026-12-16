# Build targets for the K-means programs. Binaries go to cluster/ (ignored by git).
CC      ?= cc
CFLAGS  ?= -O2 -std=c99 -Wall -Wextra
MPICC   ?= mpicc
NP      ?= 4

.PHONY: all serial run-serial mpi run-mpi clean

all: serial mpi

serial: cluster/kmeans_serial

cluster/kmeans_serial: src/kmeans_serial.c
	mkdir -p cluster outputs
	$(CC) $(CFLAGS) -o $@ $< -lm

run-serial: serial
	./cluster/kmeans_serial data/features.csv 3 300 1e-6 outputs/serial

mpi: cluster/kmeans_mpi

cluster/kmeans_mpi: src/kmeans_mpi.c
	mkdir -p cluster outputs
	$(MPICC) $(CFLAGS) -o $@ $< -lm

# Runs with 4 processes by default; override with e.g. `make run-mpi NP=8`.
run-mpi: mpi
	mpirun -np $(NP) ./cluster/kmeans_mpi data/features.csv 3 300 1e-6 outputs/mpi

clean:
	rm -f cluster/kmeans_serial cluster/kmeans_mpi
