/*
 * Final Project: Processes Communication via Shared Memory (POSIX IPC in C)
 *
 * test_unit.c - Comprehensive C unit and multi-process integration test suite.
 */

#include "shm_ipc.h"
#include "ipc_utils.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

static int g_passed = 0;
static int g_failed = 0;

#define RUN_TEST(fn) do {                                           \
    printf("[RUN ] %s...\n", #fn);                                  \
    fflush(stdout);                                                 \
    if ((fn)() == 0) {                                              \
        printf("[PASS] %s\n", #fn);                                 \
        g_passed++;                                                 \
    } else {                                                        \
        printf("[FAIL] %s\n", #fn);                                 \
        g_failed++;                                                 \
    }                                                               \
} while (0)

#define CHECK(cond) do {                                            \
    if (!(cond)) {                                                  \
        fprintf(stderr, "  Assertion failed at %s:%d: %s\n",        \
                __FILE__, __LINE__, #cond);                         \
        return -1;                                                  \
    }                                                               \
} while (0)

static void
make_test_prefix(char *buf, size_t size, const char *tag)
{
    snprintf(buf, size, "ut_%s_%d", tag, (int)getpid());
}

/*
 * Test 1: Prefix sanitization & validation
 */
static int
test_prefix_sanitization(void)
{
    char out[32];

    CHECK(ipc_sanitize_prefix("my_chan-1", out, sizeof(out)) == 0);
    CHECK(strcmp(out, "my_chan-1") == 0);

    CHECK(ipc_sanitize_prefix("///leading_slash", out, sizeof(out)) == 0);
    CHECK(strcmp(out, "leading_slash") == 0);

    CHECK(ipc_sanitize_prefix("", out, sizeof(out)) != 0);
    CHECK(ipc_sanitize_prefix("/", out, sizeof(out)) != 0);
    CHECK(ipc_sanitize_prefix("bad/slash", out, sizeof(out)) != 0);
    CHECK(ipc_sanitize_prefix("bad space", out, sizeof(out)) != 0);
    CHECK(ipc_sanitize_prefix(NULL, out, sizeof(out)) != 0);

    return 0;
}

/*
 * Test 2: Standard IEEE 802.3 CRC32 and message integrity checks
 */
static int
test_crc32_and_message_checksum(void)
{
    const char *vec = "123456789";
    uint32_t crc = ipc_crc32(vec, strlen(vec));
    CHECK(crc == 0xCBF43926U);

    shm_message_t msg;
    memset(&msg, 0, sizeof(msg));
    msg.seq = 7;
    msg.sender_pid = 1234;
    msg.type = MSG_DATA;
    snprintf(msg.payload, sizeof(msg.payload), "Hello NetBSD SHM");
    msg.length = (uint32_t)strlen(msg.payload);
    msg.timestamp_ns = 999999ULL;
    msg.checksum = shm_message_checksum(&msg);

    CHECK(shm_message_checksum(&msg) == msg.checksum);

    /* Mutate payload -> checksum must differ */
    msg.payload[0] = 'h';
    CHECK(shm_message_checksum(&msg) != msg.checksum);

    return 0;
}

/*
 * Test 3: Channel create, open, header validation, and destroy lifecycle
 */
static int
test_channel_lifecycle(void)
{
    char prefix[64];
    make_test_prefix(prefix, sizeof(prefix), "life");

    shm_channel_t owner, peer;
    CHECK(shm_channel_create(&owner, prefix) == SHM_OK);
    CHECK(owner.seg != NULL);
    CHECK(owner.seg->magic == SHM_IPC_MAGIC);
    CHECK(owner.seg->version == SHM_IPC_VERSION);
    CHECK(owner.seg->creator_pid == (int32_t)getpid());

    CHECK(shm_channel_open(&peer, prefix, 500) == SHM_OK);
    CHECK(peer.seg != NULL);
    CHECK(peer.seg->creator_pid == owner.seg->creator_pid);

    shm_channel_close(&peer);
    shm_channel_close(&owner);
    CHECK(shm_channel_destroy(prefix) == SHM_OK);

    /* Opening destroyed channel with 0 timeout should fail */
    CHECK(shm_channel_open(&peer, prefix, 0) != SHM_OK);

    return 0;
}

/*
 * Test 4: Bounded ring buffer wrap-around, full backpressure, and FIFO order
 */
static int
test_ring_wraparound_fifo(void)
{
    char prefix[64];
    make_test_prefix(prefix, sizeof(prefix), "wrap");

    shm_channel_t ch;
    CHECK(shm_channel_create(&ch, prefix) == SHM_OK);

    /* Fill ring completely to SHM_RING_CAPACITY */
    for (uint32_t i = 0; i < SHM_RING_CAPACITY; i++) {
        char buf[32];
        snprintf(buf, sizeof(buf), "item-%u", i);
        CHECK(shm_channel_send(&ch, SHM_DIR_REQ, MSG_DATA, i + 1, buf, strlen(buf), 100) == SHM_OK);
    }

    /* Ring is full: sending one more with timeout=0 must return SHM_ERR_TIMEOUT */
    CHECK(shm_channel_send(&ch, SHM_DIR_REQ, MSG_DATA, 999, "overflow", 8, 0) == SHM_ERR_TIMEOUT);

    /* Drain half (8 items) */
    for (uint32_t i = 0; i < SHM_RING_CAPACITY / 2; i++) {
        shm_message_t msg;
        char expected[32];
        snprintf(expected, sizeof(expected), "item-%u", i);
        CHECK(shm_channel_recv(&ch, SHM_DIR_REQ, &msg, 100) == SHM_OK);
        CHECK(msg.seq == i + 1);
        CHECK(strcmp(msg.payload, expected) == 0);
    }

    /* Push 8 more items to force head wrap-around past SHM_RING_CAPACITY */
    for (uint32_t i = SHM_RING_CAPACITY; i < SHM_RING_CAPACITY + (SHM_RING_CAPACITY / 2); i++) {
        char buf[32];
        snprintf(buf, sizeof(buf), "item-%u", i);
        CHECK(shm_channel_send(&ch, SHM_DIR_REQ, MSG_DATA, i + 1, buf, strlen(buf), 100) == SHM_OK);
    }

    /* Drain remaining 16 items and verify FIFO order */
    for (uint32_t i = SHM_RING_CAPACITY / 2; i < SHM_RING_CAPACITY + (SHM_RING_CAPACITY / 2); i++) {
        shm_message_t msg;
        char expected[32];
        snprintf(expected, sizeof(expected), "item-%u", i);
        CHECK(shm_channel_recv(&ch, SHM_DIR_REQ, &msg, 100) == SHM_OK);
        CHECK(msg.seq == i + 1);
        CHECK(strcmp(msg.payload, expected) == 0);
    }

    shm_channel_close(&ch);
    shm_channel_destroy(prefix);
    return 0;
}

/*
 * Test 5: Receive timeout on empty channel
 */
static int
test_empty_recv_timeout(void)
{
    char prefix[64];
    make_test_prefix(prefix, sizeof(prefix), "tout");

    shm_channel_t ch;
    CHECK(shm_channel_create(&ch, prefix) == SHM_OK);

    shm_message_t msg;
    CHECK(shm_channel_recv(&ch, SHM_DIR_REQ, &msg, 0) == SHM_ERR_TIMEOUT);
    CHECK(shm_channel_recv(&ch, SHM_DIR_REQ, &msg, 80) == SHM_ERR_TIMEOUT);

    shm_channel_close(&ch);
    shm_channel_destroy(prefix);
    return 0;
}

/*
 * Test 6: Corruption detection via CRC32 mismatch
 */
static int
test_corrupt_payload_detection(void)
{
    char prefix[64];
    make_test_prefix(prefix, sizeof(prefix), "crc");

    shm_channel_t ch;
    CHECK(shm_channel_create(&ch, prefix) == SHM_OK);

    const char *text = "Integrity Check Payload";
    CHECK(shm_channel_send(&ch, SHM_DIR_REQ, MSG_DATA, 1, text, strlen(text), 100) == SHM_OK);

    /* Simulate memory corruption inside slot 0 */
    ch.seg->req_ring.slots[0].payload[0] = 'X';

    shm_message_t msg;
    CHECK(shm_channel_recv(&ch, SHM_DIR_REQ, &msg, 100) == SHM_ERR_CHECKSUM);

    shm_channel_close(&ch);
    shm_channel_destroy(prefix);
    return 0;
}

/*
 * Test 7: Graceful shutdown wakeup across forked processes
 */
static int
test_shutdown_wakeup(void)
{
    char prefix[64];
    make_test_prefix(prefix, sizeof(prefix), "shut");

    shm_channel_t ch;
    CHECK(shm_channel_create(&ch, prefix) == SHM_OK);

    pid_t pid = fork();
    CHECK(pid >= 0);

    if (pid == 0) {
        shm_channel_close(&ch);
        shm_channel_t child_ch;
        if (shm_channel_open(&child_ch, prefix, 2000) != SHM_OK) {
            _exit(2);
        }
        shm_message_t msg;
        /* Block indefinitely until shutdown is requested */
        int rc = shm_channel_recv(&child_ch, SHM_DIR_REQ, &msg, -1);
        shm_channel_close(&child_ch);
        _exit((rc == SHM_ERR_SHUTDOWN) ? 0 : 3);
    }

    ipc_sleep_ms(120);
    shm_channel_request_shutdown(&ch);

    int status = 0;
    CHECK(waitpid(pid, &status, 0) == pid);
    CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0);

    shm_channel_close(&ch);
    shm_channel_destroy(prefix);
    return 0;
}

/*
 * Test 8: High-volume streaming stress test across two processes (500 messages > ring capacity 16)
 */
static int
test_multiprocess_streaming_stress(void)
{
    const int TOTAL = 500;
    char prefix[64];
    make_test_prefix(prefix, sizeof(prefix), "stream");

    shm_channel_t ch;
    CHECK(shm_channel_create(&ch, prefix) == SHM_OK);

    pid_t pid = fork();
    CHECK(pid >= 0);

    if (pid == 0) {
        shm_channel_close(&ch);
        shm_channel_t child_ch;
        if (shm_channel_open(&child_ch, prefix, 5000) != SHM_OK) {
            _exit(10);
        }

        for (int i = 1; i <= TOTAL; i++) {
            shm_message_t req;
            char expected[64];
            snprintf(expected, sizeof(expected), "req-%d", i);
            if (shm_channel_recv(&child_ch, SHM_DIR_REQ, &req, 5000) != SHM_OK) {
                shm_channel_close(&child_ch);
                _exit(11);
            }
            if (req.seq != (uint32_t)i || req.type != MSG_DATA ||
                strcmp(req.payload, expected) != 0) {
                shm_channel_close(&child_ch);
                _exit(12);
            }
        }

        /* Send single summary ACK once all 500 streamed messages are verified */
        const char *done = "STREAM_OK_500";
        if (shm_channel_send(&child_ch, SHM_DIR_ACK, MSG_ACK, (uint32_t)TOTAL,
                             done, strlen(done), 5000) != SHM_OK) {
            shm_channel_close(&child_ch);
            _exit(13);
        }

        shm_channel_close(&child_ch);
        _exit(0);
    }

    /* Parent streams 500 messages continuously, exercising semaphore backpressure */
    for (int i = 1; i <= TOTAL; i++) {
        char payload[64];
        snprintf(payload, sizeof(payload), "req-%d", i);
        CHECK(shm_channel_send(&ch, SHM_DIR_REQ, MSG_DATA, (uint32_t)i,
                               payload, strlen(payload), 5000) == SHM_OK);
    }

    shm_message_t ack;
    CHECK(shm_channel_recv(&ch, SHM_DIR_ACK, &ack, 5000) == SHM_OK);
    CHECK(ack.seq == (uint32_t)TOTAL);
    CHECK(ack.type == MSG_ACK);
    CHECK(ack.sender_pid == (int32_t)pid);
    CHECK(strcmp(ack.payload, "STREAM_OK_500") == 0);

    int status = 0;
    CHECK(waitpid(pid, &status, 0) == pid);
    CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0);

    shm_channel_close(&ch);
    shm_channel_destroy(prefix);
    return 0;
}

/*
 * Test 9: High-volume bidirectional Request-ACK ping-pong across two processes (200 round-trips)
 */
static int
test_multiprocess_bidirectional_stress(void)
{
    const int TOTAL = 200;
    char prefix[64];
    make_test_prefix(prefix, sizeof(prefix), "bidir");

    shm_channel_t ch;
    CHECK(shm_channel_create(&ch, prefix) == SHM_OK);

    pid_t pid = fork();
    CHECK(pid >= 0);

    if (pid == 0) {
        shm_channel_close(&ch);
        shm_channel_t child_ch;
        if (shm_channel_open(&child_ch, prefix, 5000) != SHM_OK) {
            _exit(20);
        }

        for (int i = 1; i <= TOTAL; i++) {
            shm_message_t req;
            if (shm_channel_recv(&child_ch, SHM_DIR_REQ, &req, 5000) != SHM_OK) {
                shm_channel_close(&child_ch);
                _exit(21);
            }
            if (req.seq != (uint32_t)i || req.type != MSG_DATA) {
                shm_channel_close(&child_ch);
                _exit(22);
            }

            char reply[64];
            snprintf(reply, sizeof(reply), "ack-%d", i);
            if (shm_channel_send(&child_ch, SHM_DIR_ACK, MSG_ACK, (uint32_t)i,
                                 reply, strlen(reply), 5000) != SHM_OK) {
                shm_channel_close(&child_ch);
                _exit(23);
            }
        }

        shm_channel_close(&child_ch);
        _exit(0);
    }

    for (int i = 1; i <= TOTAL; i++) {
        char payload[64];
        snprintf(payload, sizeof(payload), "req-%d", i);
        CHECK(shm_channel_send(&ch, SHM_DIR_REQ, MSG_DATA, (uint32_t)i,
                               payload, strlen(payload), 5000) == SHM_OK);

        shm_message_t ack;
        char expected[64];
        snprintf(expected, sizeof(expected), "ack-%d", i);
        CHECK(shm_channel_recv(&ch, SHM_DIR_ACK, &ack, 5000) == SHM_OK);
        CHECK(ack.seq == (uint32_t)i);
        CHECK(ack.type == MSG_ACK);
        CHECK(ack.sender_pid == (int32_t)pid);
        CHECK(strcmp(ack.payload, expected) == 0);
    }

    int status = 0;
    CHECK(waitpid(pid, &status, 0) == pid);
    CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0);

    shm_channel_close(&ch);
    shm_channel_destroy(prefix);
    return 0;
}

int
main(void)
{
    printf("==================================================\n");
    printf("   Shared Memory IPC - C Unit & Stress Test Suite \n");
    printf("==================================================\n");

    RUN_TEST(test_prefix_sanitization);
    RUN_TEST(test_crc32_and_message_checksum);
    RUN_TEST(test_channel_lifecycle);
    RUN_TEST(test_ring_wraparound_fifo);
    RUN_TEST(test_empty_recv_timeout);
    RUN_TEST(test_corrupt_payload_detection);
    RUN_TEST(test_shutdown_wakeup);
    RUN_TEST(test_multiprocess_streaming_stress);
    RUN_TEST(test_multiprocess_bidirectional_stress);

    printf("==================================================\n");
    printf("Unit Test Summary: %d PASSED, %d FAILED\n", g_passed, g_failed);
    printf("==================================================\n");

    return (g_failed == 0) ? EXIT_SUCCESS : EXIT_FAILURE;
}
