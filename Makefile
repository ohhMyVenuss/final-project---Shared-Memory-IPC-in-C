#
# Makefile for Processes Communication via Shared Memory (POSIX IPC in C)
# Compatible with NetBSD make (pmake) and GNU make
#

CC ?= gcc
CFLAGS = -Wall -Wextra -Werror -pedantic -std=c99 -D_NETBSD_SOURCE -D_POSIX_C_SOURCE=200809L -Iinclude -O2 -g
LDFLAGS = -lrt -pthread

CORE_SRCS = src/ipc_utils.c src/shm_channel.c
CORE_OBJS = src/ipc_utils.o src/shm_channel.o
HEADERS   = include/shm_ipc.h include/ipc_utils.h

BINS = shm_writer shm_reader shm_fork_demo test_ipc

all: $(BINS)

shm_writer: $(CORE_OBJS) src/writer.o
	$(CC) $(CFLAGS) $(CORE_OBJS) src/writer.o -o $@ $(LDFLAGS)

shm_reader: $(CORE_OBJS) src/reader.o
	$(CC) $(CFLAGS) $(CORE_OBJS) src/reader.o -o $@ $(LDFLAGS)

shm_fork_demo: $(CORE_OBJS) src/demo_fork.o
	$(CC) $(CFLAGS) $(CORE_OBJS) src/demo_fork.o -o $@ $(LDFLAGS)

test_ipc: $(CORE_OBJS) tests/test_unit.o
	$(CC) $(CFLAGS) $(CORE_OBJS) tests/test_unit.o -o $@ $(LDFLAGS)

.c.o:
	$(CC) $(CFLAGS) -c $< -o $@

test: all
	@chmod +x tests/run_tests.sh
	@./tests/run_tests.sh

clean:
	rm -f $(BINS) src/*.o tests/*.o *.core

.PHONY: all test clean
