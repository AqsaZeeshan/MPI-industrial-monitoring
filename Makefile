# Builds the two required programs into bin/ (ignored by git).
#   make            build both
#   make check      run serial, then parallel with 4 processes and the built-in check
# The full experiment (correctness check + scaling sweep + results.csv + plots) is ./run.sh
CC      ?= cc
MPICC   ?= mpicc
CFLAGS  ?= -O2 -std=c99 -Wall -Wextra
NP      ?= 4

.PHONY: all serial parallel check clean

all: serial parallel

serial: bin/serial
parallel: bin/parallel

bin/serial: src/serial.c
	mkdir -p bin outputs
	$(CC) $(CFLAGS) -o $@ $< -lm

bin/parallel: src/parallel.c
	mkdir -p bin outputs
	$(MPICC) $(CFLAGS) -o $@ $< -lm

check: all
	./bin/serial data/features.csv 3 300 1e-6 outputs/serial
	mpirun -np $(NP) ./bin/parallel data/features.csv 3 300 1e-6 outputs/parallel outputs/serial

clean:
	rm -rf bin
