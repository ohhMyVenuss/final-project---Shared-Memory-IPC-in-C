/*
 * Final Project: Processes Communication via Shared Memory (POSIX IPC in C)
 *
 * ipc_utils.h - Helper utilities for CRC32, timestamps, semaphore waiting,
 *               string handling, and POSIX signal management.
 */

#ifndef IPC_UTILS_H
#define IPC_UTILS_H

#include <stddef.h>
#include <stdint.h>
#include <signal.h>
#include <semaphore.h>

/*
 * Compute standard IEEE 802.3 CRC32 checksum over a byte buffer.
 */
uint32_t ipc_crc32(const void *data, size_t len);

/*
 * Return current realtime timestamp in nanoseconds (for latency / logging).
 */
uint64_t ipc_now_ns(void);

/*
 * Sleep for the specified number of milliseconds (EINTR-safe).
 */
void ipc_sleep_ms(int ms);

/*
 * Wait on a POSIX semaphore with optional timeout (in milliseconds) and EINTR retry.
 * timeout_ms < 0  : block indefinitely (sem_wait)
 * timeout_ms == 0 : non-blocking check (sem_trywait)
 * timeout_ms > 0  : wait up to timeout_ms ms (sem_timedwait)
 * Returns 0 on success, -1 on error (with errno preserved, e.g. ETIMEDOUT, EAGAIN, EINTR).
 */
int ipc_sem_wait_ms(sem_t *sem, int timeout_ms, const volatile sig_atomic_t *abort_flag);

/*
 * Install a POSIX signal handler (SIGINT, SIGTERM) without SA_RESTART
 * so blocking calls wake up cleanly upon termination signals.
 */
int ipc_install_signal_handlers(void (*handler)(int));

/*
 * Validate and normalize an IPC channel prefix name.
 * Strips any leading '/' and ensures safe alphanumeric/underscore/dash characters.
 * Returns 0 on success, -1 if invalid.
 */
int ipc_sanitize_prefix(const char *input, char *out, size_t out_size);

#endif /* IPC_UTILS_H */
