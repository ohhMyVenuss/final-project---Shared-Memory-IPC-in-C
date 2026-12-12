/*
 * Final Project: Processes Communication via Shared Memory (POSIX IPC in C)
 *
 * ipc_utils.c - Implementation of CRC32, timestamps, semaphore waiting,
 *               signal setup, and prefix sanitization utilities.
 */

#include "ipc_utils.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

/*
 * Standard IEEE 802.3 CRC32 (polynomial 0xEDB88320 reflected).
 */
uint32_t
ipc_crc32(const void *data, size_t len)
{
    if (data == NULL || len == 0) {
        return 0U;
    }

    const uint8_t *bytes = (const uint8_t *)data;
    uint32_t crc = 0xFFFFFFFFU;

    for (size_t i = 0; i < len; i++) {
        crc ^= (uint32_t)bytes[i];
        for (int bit = 0; bit < 8; bit++) {
            if (crc & 1U) {
                crc = (crc >> 1) ^ 0xEDB88320U;
            } else {
                crc >>= 1;
            }
        }
    }

    return ~crc;
}

/*
 * Return current CLOCK_REALTIME timestamp in nanoseconds.
 */
uint64_t
ipc_now_ns(void)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_REALTIME, &ts) != 0) {
        return 0ULL;
    }
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

/*
 * Sleep for `ms` milliseconds, retrying across EINTR if interrupted.
 */
void
ipc_sleep_ms(int ms)
{
    if (ms <= 0) {
        return;
    }

    struct timespec req;
    req.tv_sec = ms / 1000;
    req.tv_nsec = (long)(ms % 1000) * 1000000L;

    struct timespec rem;
    while (nanosleep(&req, &rem) == -1 && errno == EINTR) {
        req = rem;
    }
}

/*
 * Compute an absolute CLOCK_REALTIME deadline `timeout_ms` from now.
 */
static int
compute_abs_deadline(int timeout_ms, struct timespec *abs_ts)
{
    if (clock_gettime(CLOCK_REALTIME, abs_ts) != 0) {
        return -1;
    }
    long add_sec = timeout_ms / 1000;
    long add_nsec = (long)(timeout_ms % 1000) * 1000000L;

    abs_ts->tv_sec += add_sec;
    abs_ts->tv_nsec += add_nsec;
    if (abs_ts->tv_nsec >= 1000000000L) {
        abs_ts->tv_sec += 1;
        abs_ts->tv_nsec -= 1000000000L;
    }
    return 0;
}

/*
 * Wait on a semaphore supporting infinite, zero (non-blocking), and timed modes.
 */
int
ipc_sem_wait_ms(sem_t *sem, int timeout_ms, const volatile sig_atomic_t *abort_flag)
{
    if (sem == NULL) {
        errno = EINVAL;
        return -1;
    }

    if (timeout_ms == 0) {
        if (abort_flag != NULL && *abort_flag) {
            errno = EINTR;
            return -1;
        }
        if (sem_trywait(sem) == 0) {
            return 0;
        }
        /* Normalize EAGAIN to ETIMEDOUT for unified timeout callers */
        if (errno == EAGAIN) {
            errno = ETIMEDOUT;
        }
        return -1;
    }

    if (timeout_ms < 0) {
        while (1) {
            if (abort_flag != NULL && *abort_flag) {
                errno = EINTR;
                return -1;
            }
            if (sem_wait(sem) == 0) {
                return 0;
            }
            if (errno != EINTR) {
                return -1;
            }
        }
    }

    struct timespec deadline;
    if (compute_abs_deadline(timeout_ms, &deadline) != 0) {
        return -1;
    }

    while (1) {
        if (abort_flag != NULL && *abort_flag) {
            errno = EINTR;
            return -1;
        }
        if (sem_timedwait(sem, &deadline) == 0) {
            return 0;
        }
        if (errno != EINTR) {
            return -1;
        }
    }
}

/*
 * Install SIGINT and SIGTERM handlers without SA_RESTART.
 */
int
ipc_install_signal_handlers(void (*handler)(int))
{
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = handler;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0; /* Do not set SA_RESTART so sem_wait wakes on signal */

    if (sigaction(SIGINT, &sa, NULL) != 0) {
        return -1;
    }
    if (sigaction(SIGTERM, &sa, NULL) != 0) {
        return -1;
    }
    return 0;
}

/*
 * Sanitize prefix string: strip leading '/', allow [A-Za-z0-9_-], reject empty/too long.
 */
int
ipc_sanitize_prefix(const char *input, char *out, size_t out_size)
{
    if (input == NULL || out == NULL || out_size < 2) {
        return -1;
    }

    while (*input == '/') {
        input++;
    }

    size_t len = strlen(input);
    if (len == 0 || len >= out_size) {
        return -1;
    }

    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)input[i];
        if (!isalnum(c) && c != '_' && c != '-') {
            return -1;
        }
        out[i] = (char)c;
    }
    out[len] = '\0';
    return 0;
}
