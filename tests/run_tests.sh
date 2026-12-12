#!/bin/sh
#
# run_tests.sh - End-to-end automated test runner for Shared Memory IPC on NetBSD
#

set -u

PASSED=0
FAILED=0
TMP_DIR="/tmp/shm_ipc_e2e_$$"
PREFIX="e2e_$$"

cleanup() {
    rm -rf "${TMP_DIR}"
}
trap cleanup EXIT INT TERM

mkdir -p "${TMP_DIR}"

pass_case() {
    echo "[PASS] $1"
    PASSED=$((PASSED + 1))
}

fail_case() {
    echo "[FAIL] $1"
    FAILED=$((FAILED + 1))
}

echo "=================================================="
echo "   Shared Memory IPC - End-to-End Test Suite      "
echo "=================================================="

# 1. Run C Unit & Stress Test Suite
echo "--- Step 1: C Unit & Concurrency Tests ---"
if ./test_ipc; then
    pass_case "C Unit & Concurrency Stress Suite (9/9)"
else
    fail_case "C Unit & Concurrency Stress Suite"
fi

# 2. Run fork() Parent-Child Demonstration
echo "--- Step 2: Fork Parent-Child Bidirectional Demo ---"
if ./shm_fork_demo -n 20 -p "${PREFIX}_fork" > "${TMP_DIR}/fork.log" 2>&1; then
    if grep -q "Summary: 20 messages exchanged" "${TMP_DIR}/fork.log" && \
       grep -q "20/20 messages acknowledged" "${TMP_DIR}/fork.log"; then
        pass_case "shm_fork_demo exchanged 20 bidirectional messages"
    else
        fail_case "shm_fork_demo output missing expected summary"
    fi
else
    fail_case "shm_fork_demo exited with error"
fi

# 3. Two Independent Processes: Sequential (Writer runs first, Reader consumes & unlinks)
echo "--- Step 3: Unidirectional Independent Processes (Sequential) ---"
if ./shm_writer -p "${PREFIX}_seq" -n 5 > "${TMP_DIR}/w_seq.log" 2>&1 && \
   ./shm_reader -p "${PREFIX}_seq" -w 2000 > "${TMP_DIR}/r_seq.log" 2>&1; then
    if grep -q "Total DATA messages: 5, CRC errors: 0" "${TMP_DIR}/r_seq.log"; then
        pass_case "Sequential shm_writer -> shm_reader (5 messages, 0 CRC errors)"
    else
        fail_case "Sequential shm_reader count/CRC check failed"
    fi
else
    fail_case "Sequential shm_writer/shm_reader execution failed"
fi

# 4. Two Independent Processes: Concurrent Bidirectional Request-ACK
echo "--- Step 4: Concurrent Bidirectional Request-ACK ---"
./shm_reader -p "${PREFIX}_bidir" -b -w 5000 -t 5000 > "${TMP_DIR}/r_bidir.log" 2>&1 &
R_PID=$!
./shm_writer -p "${PREFIX}_bidir" -b -n 25 -t 5000 > "${TMP_DIR}/w_bidir.log" 2>&1
W_RC=$?
wait "${R_PID}"
R_RC=$?

if [ "${W_RC}" -eq 0 ] && [ "${R_RC}" -eq 0 ]; then
    ACK_COUNT=$(grep -c "<- ACK seq=" "${TMP_DIR}/w_bidir.log" || true)
    if [ "${ACK_COUNT}" -ge 25 ] && grep -q "Total DATA messages: 25, CRC errors: 0" "${TMP_DIR}/r_bidir.log"; then
        pass_case "Concurrent bidirectional shm_writer <-> shm_reader (25 REQ + ACKs)"
    else
        fail_case "Concurrent bidirectional counts mismatch (ACK_COUNT=${ACK_COUNT})"
    fi
else
    fail_case "Concurrent bidirectional exit codes (W=${W_RC}, R=${R_RC})"
fi

# 5. Single Message Mode (-m)
echo "--- Step 5: Single Message Mode (-m) ---"
if ./shm_writer -p "${PREFIX}_single" -m "Hello from NetBSD IPC!" > "${TMP_DIR}/w_single.log" 2>&1 && \
   ./shm_reader -p "${PREFIX}_single" -w 2000 > "${TMP_DIR}/r_single.log" 2>&1; then
    if grep -q "Hello from NetBSD IPC!" "${TMP_DIR}/r_single.log"; then
        pass_case "Single message delivery (-m)"
    else
        fail_case "Single message payload missing"
    fi
else
    fail_case "Single message execution failed"
fi

# 6. Interactive Stdin Pipe Mode (-i)
echo "--- Step 6: Interactive Pipe Mode (-i) ---"
printf "First interactive line\nSecond interactive line\nquit\n" | \
    ./shm_writer -p "${PREFIX}_stdin" -i > "${TMP_DIR}/w_stdin.log" 2>&1
W_STDIN_RC=$?
./shm_reader -p "${PREFIX}_stdin" -w 2000 > "${TMP_DIR}/r_stdin.log" 2>&1
R_STDIN_RC=$?
if [ "${W_STDIN_RC}" -eq 0 ] && [ "${R_STDIN_RC}" -eq 0 ] && \
   grep -q "First interactive line" "${TMP_DIR}/r_stdin.log" && \
   grep -q "Second interactive line" "${TMP_DIR}/r_stdin.log"; then
    pass_case "Interactive stdin mode (-i) with 'quit' termination"
else
    fail_case "Interactive stdin mode failed"
fi

# 7. Error Handling: Reader on non-existent prefix times out cleanly
echo "--- Step 7: Error Handling & Negative Tests ---"
./shm_reader -p "${PREFIX}_missing" -w 150 > "${TMP_DIR}/err_missing.log" 2>&1
MISS_RC=$?
if [ "${MISS_RC}" -ne 0 ]; then
    pass_case "Reader fails cleanly when channel does not exist (exit=${MISS_RC})"
else
    fail_case "Reader should have failed on non-existent channel"
fi

# 8. Invalid Prefix Rejection
./shm_writer -p "bad/prefix" > "${TMP_DIR}/err_prefix.log" 2>&1
BAD_RC=$?
if [ "${BAD_RC}" -ne 0 ]; then
    pass_case "Writer rejects unsafe prefix with '/' (exit=${BAD_RC})"
else
    fail_case "Writer should have rejected unsafe prefix"
fi

# 9. Graceful Signal Handling (SIGTERM) & Cleanup Verification
echo "--- Step 8: Signal Handling (SIGTERM) & Resource Cleanup ---"
./shm_writer -p "${PREFIX}_sig" -n 100 -d 50 > "${TMP_DIR}/w_sig.log" 2>&1 &
W_SIG_PID=$!
sleep 1
kill -TERM "${W_SIG_PID}" 2>/dev/null || true
wait "${W_SIG_PID}" 2>/dev/null
# Verify shared memory was unlinked so a subsequent reader fails to find it
./shm_reader -p "${PREFIX}_sig" -w 100 > "${TMP_DIR}/r_sig.log" 2>&1
R_SIG_RC=$?
if grep -q "Signal received, shutting down" "${TMP_DIR}/w_sig.log" && [ "${R_SIG_RC}" -ne 0 ]; then
    pass_case "Writer handles SIGTERM gracefully and unlinks shared memory"
else
    fail_case "Writer SIGTERM cleanup verification failed"
fi

echo "=================================================="
echo "End-to-End Test Summary: ${PASSED} PASSED, ${FAILED} FAILED"
echo "=================================================="

if [ "${FAILED}" -eq 0 ]; then
    echo "ALL END-TO-END TESTS PASSED!"
    exit 0
else
    exit 1
fi
