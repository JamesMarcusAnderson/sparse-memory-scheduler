CC ?= cc
CFLAGS ?= -std=c11 -O2 -Wall -Wextra -Wpedantic

SRC = amms_prng.c amms_memsim.c amms_workload.c amms_scheduler.c amms_bench.c
OBJ = $(SRC:.c=.o)

all: amms

amms: main.c $(OBJ)
	$(CC) $(CFLAGS) -o $@ main.c $(OBJ)

tests/test_amms: tests/test_amms.c $(OBJ)
	$(CC) $(CFLAGS) -I. -o $@ tests/test_amms.c $(OBJ)

test: tests/test_amms
	tests/test_amms

run: amms
	./amms

small: amms
	./amms small

clean:
	rm -f amms tests/test_amms $(OBJ)

.PHONY: all test run small clean
