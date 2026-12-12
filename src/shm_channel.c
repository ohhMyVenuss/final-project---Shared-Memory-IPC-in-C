/*
 * Final Project: Processes Communication via Shared Memory (POSIX IPC in C)
 *
 * shm_channel.c - Implementation of POSIX shared memory channel lifecycle,
 *                 semaphore synchronization, ring buffer operations, and CRC32 checks.
 */

#include "shm_ipc.h"
#include "ipc_utils.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

/*
 * Format all POSIX IPC object names derived from the given prefix.
 */
static int
build_ipc_names(shm_channel_t *ch, const char *prefix)
{
    const char *raw = (prefix != NULL && prefix[0] != '\0') ? prefix : SHM_DEFAULT_PREFIX;
    if (ipc_sanitize_prefix(raw, ch->prefix, sizeof(ch->prefix)) != 0) {
        return SHM_ERR_INVALID;
    }

    snprintf(ch->shm_name, sizeof(ch->shm_name), "/%s_shm", ch->prefix);
    snprintf(ch->req_empty_name, sizeof(ch->req_empty_name), "/%s_re", ch->prefix);
    snprintf(ch->req_full_name, sizeof(ch->req_full_name), "/%s_rf", ch->prefix);
    snprintf(ch->req_mutex_name, sizeof(ch->req_mutex_name), "/%s_rm", ch->prefix);
    snprintf(ch->ack_empty_name, sizeof(ch->ack_empty_name), "/%s_ae", ch->prefix);
    snprintf(ch->ack_full_name, sizeof(ch->ack_full_name), "/%s_af", ch->prefix);
    snprintf(ch->ack_mutex_name, sizeof(ch->ack_mutex_name), "/%s_am", ch->prefix);

    return SHM_OK;
}

/*
 * Initialize all fields of an shm_channel_t handle to safe closed defaults.
 */
static void
reset_channel_handle(shm_channel_t *ch)
{
    memset(ch, 0, sizeof(*ch));
    ch->shm_fd = -1;
    ch->seg = NULL;
    ch->req_empty = SEM_FAILED;
    ch->req_full = SEM_FAILED;
    ch->req_mutex = SEM_FAILED;
    ch->ack_empty = SEM_FAILED;
    ch->ack_full = SEM_FAILED;
    ch->ack_mutex = SEM_FAILED;
}

/*
 * Compute CRC32 over message header fields (excluding checksum itself) and payload.
 */
uint32_t
shm_message_checksum(const shm_message_t *msg)
{
    if (msg == NULL) {
        return 0U;
    }

    /* Checksum covers seq, sender_pid, type, length, timestamp_ns, and valid payload bytes */
    struct {
        uint32_t seq;
        int32_t  sender_pid;
        uint32_t type;
        uint32_t length;
        uint64_t timestamp_ns;
    } hdr;

    hdr.seq = msg->seq;
    hdr.sender_pid = msg->sender_pid;
    hdr.type = msg->type;
    hdr.length = msg->length;
    hdr.timestamp_ns = msg->timestamp_ns;

    uint32_t len = msg->length;
    if (len >= SHM_MAX_PAYLOAD) {
        len = SHM_MAX_PAYLOAD - 1U;
    }

    uint8_t buf[sizeof(hdr) + SHM_MAX_PAYLOAD];
    memcpy(buf, &hdr, sizeof(hdr));
    if (len > 0U) {
        memcpy(buf + sizeof(hdr), msg->payload, len);
    }

    return ipc_crc32(buf, sizeof(hdr) + len);
}

/*
 * Create a new POSIX shared memory segment and associated semaphores.
 */
int
shm_channel_create(shm_channel_t *ch, const char *prefix)
{
    if (ch == NULL) {
        return SHM_ERR_INVALID;
    }

    reset_channel_handle(ch);
    if (build_ipc_names(ch, prefix) != SHM_OK) {
        return SHM_ERR_INVALID;
    }

    /* Clean up any leftover objects from an abrupt prior crash */
    shm_channel_destroy(ch->prefix);

    ch->shm_fd = shm_open(ch->shm_name, O_CREAT | O_EXCL | O_RDWR, 0600);
    if (ch->shm_fd < 0) {
        return SHM_ERR_SYS;
    }

    if (ftruncate(ch->shm_fd, (off_t)sizeof(shm_segment_t)) != 0) {
        shm_channel_close(ch);
        shm_channel_destroy(ch->prefix);
        return SHM_ERR_SYS;
    }

    void *mapped = mmap(NULL, sizeof(shm_segment_t), PROT_READ | PROT_WRITE,
                        MAP_SHARED, ch->shm_fd, 0);
    close(ch->shm_fd);
    ch->shm_fd = -1;

    if (mapped == MAP_FAILED) {
        shm_channel_destroy(ch->prefix);
        return SHM_ERR_SYS;
    }

    ch->seg = (shm_segment_t *)mapped;
    ch->is_owner = 1;

    /* Zero-initialize shared segment before setting magic & version */
    memset(ch->seg, 0, sizeof(shm_segment_t));
    ch->seg->creator_pid = (int32_t)getpid();
    ch->seg->shutdown_flag = 0;

    /* Create forward channel (req_ring) semaphores */
    ch->req_empty = sem_open(ch->req_empty_name, O_CREAT | O_EXCL, 0600, SHM_RING_CAPACITY);
    ch->req_full  = sem_open(ch->req_full_name,  O_CREAT | O_EXCL, 0600, 0);
    ch->req_mutex = sem_open(ch->req_mutex_name, O_CREAT | O_EXCL, 0600, 1);

    /* Create reply channel (ack_ring) semaphores */
    ch->ack_empty = sem_open(ch->ack_empty_name, O_CREAT | O_EXCL, 0600, SHM_RING_CAPACITY);
    ch->ack_full  = sem_open(ch->ack_full_name,  O_CREAT | O_EXCL, 0600, 0);
    ch->ack_mutex = sem_open(ch->ack_mutex_name, O_CREAT | O_EXCL, 0600, 1);

    if (ch->req_empty == SEM_FAILED || ch->req_full == SEM_FAILED ||
        ch->req_mutex == SEM_FAILED || ch->ack_empty == SEM_FAILED ||
        ch->ack_full == SEM_FAILED  || ch->ack_mutex == SEM_FAILED) {
        shm_channel_close(ch);
        shm_channel_destroy(ch->prefix);
        return SHM_ERR_SYS;
    }

    /* Publish magic & version last with release fence so readers see initialized state */
    __atomic_thread_fence(__ATOMIC_RELEASE);
    ch->seg->version = SHM_IPC_VERSION;
    __atomic_store_n(&ch->seg->magic, SHM_IPC_MAGIC, __ATOMIC_RELEASE);

    return SHM_OK;
}

/*
 * Open an existing POSIX shared memory channel with optional retry timeout.
 */
int
shm_channel_open(shm_channel_t *ch, const char *prefix, int timeout_ms)
{
    if (ch == NULL) {
        return SHM_ERR_INVALID;
    }

    reset_channel_handle(ch);
    if (build_ipc_names(ch, prefix) != SHM_OK) {
        return SHM_ERR_INVALID;
    }

    int elapsed_ms = 0;
    const int step_ms = 50;

    /* Step 1: Open shared memory object, retrying until timeout_ms if not yet created */
    while (1) {
        ch->shm_fd = shm_open(ch->shm_name, O_RDWR, 0600);
        if (ch->shm_fd >= 0) {
            break;
        }
        if (errno != ENOENT || timeout_ms <= 0 || elapsed_ms >= timeout_ms) {
            return (errno == ENOENT && timeout_ms > 0) ? SHM_ERR_TIMEOUT : SHM_ERR_SYS;
        }
        ipc_sleep_ms(step_ms);
        elapsed_ms += step_ms;
    }

    /* Step 2: Wait until ftruncate has expanded the segment to full size */
    struct stat st;
    while (1) {
        if (fstat(ch->shm_fd, &st) == 0 && st.st_size >= (off_t)sizeof(shm_segment_t)) {
            break;
        }
        if (timeout_ms <= 0 || elapsed_ms >= timeout_ms) {
            shm_channel_close(ch);
            return SHM_ERR_TIMEOUT;
        }
        ipc_sleep_ms(step_ms);
        elapsed_ms += step_ms;
    }

    /* Step 3: Map shared memory segment */
    void *mapped = mmap(NULL, sizeof(shm_segment_t), PROT_READ | PROT_WRITE,
                        MAP_SHARED, ch->shm_fd, 0);
    close(ch->shm_fd);
    ch->shm_fd = -1;

    if (mapped == MAP_FAILED) {
        return SHM_ERR_SYS;
    }
    ch->seg = (shm_segment_t *)mapped;
    ch->is_owner = 0;

    /* Step 4: Wait for magic header initialization */
    while (__atomic_load_n(&ch->seg->magic, __ATOMIC_ACQUIRE) != SHM_IPC_MAGIC) {
        if (timeout_ms <= 0 || elapsed_ms >= timeout_ms) {
            shm_channel_close(ch);
            return SHM_ERR_PROTO;
        }
        ipc_sleep_ms(step_ms);
        elapsed_ms += step_ms;
    }

    if (ch->seg->version != SHM_IPC_VERSION) {
        shm_channel_close(ch);
        return SHM_ERR_PROTO;
    }

    /* Step 5: Open all 6 named semaphores */
    while (1) {
        if (ch->req_empty == SEM_FAILED) ch->req_empty = sem_open(ch->req_empty_name, 0);
        if (ch->req_full  == SEM_FAILED) ch->req_full  = sem_open(ch->req_full_name, 0);
        if (ch->req_mutex == SEM_FAILED) ch->req_mutex = sem_open(ch->req_mutex_name, 0);
        if (ch->ack_empty == SEM_FAILED) ch->ack_empty = sem_open(ch->ack_empty_name, 0);
        if (ch->ack_full  == SEM_FAILED) ch->ack_full  = sem_open(ch->ack_full_name, 0);
        if (ch->ack_mutex == SEM_FAILED) ch->ack_mutex = sem_open(ch->ack_mutex_name, 0);

        if (ch->req_empty != SEM_FAILED && ch->req_full != SEM_FAILED &&
            ch->req_mutex != SEM_FAILED && ch->ack_empty != SEM_FAILED &&
            ch->ack_full != SEM_FAILED  && ch->ack_mutex != SEM_FAILED) {
            break;
        }

        if (errno != ENOENT || timeout_ms <= 0 || elapsed_ms >= timeout_ms) {
            shm_channel_close(ch);
            return SHM_ERR_SYS;
        }
        ipc_sleep_ms(step_ms);
        elapsed_ms += step_ms;
    }

    return SHM_OK;
}

/*
 * Helper to select the ring buffer and semaphore triad for a given direction.
 */
static void
select_ring_and_sems(shm_channel_t *ch, shm_dir_t dir,
                     shm_ring_t **ring, sem_t **empty, sem_t **full, sem_t **mutex)
{
    if (dir == SHM_DIR_ACK) {
        *ring  = &ch->seg->ack_ring;
        *empty = ch->ack_empty;
        *full  = ch->ack_full;
        *mutex = ch->ack_mutex;
    } else {
        *ring  = &ch->seg->req_ring;
        *empty = ch->req_empty;
        *full  = ch->req_full;
        *mutex = ch->req_mutex;
    }
}

/*
 * Enqueue a message into the selected ring buffer.
 */
int
shm_channel_send(shm_channel_t *ch, shm_dir_t dir, shm_msg_type_t type,
                 uint32_t seq, const void *data, size_t len, int timeout_ms)
{
    if (ch == NULL || ch->seg == NULL) {
        return SHM_ERR_INVALID;
    }
    if (len >= SHM_MAX_PAYLOAD) {
        return SHM_ERR_INVALID;
    }
    if (len > 0 && data == NULL) {
        return SHM_ERR_INVALID;
    }
    if (ch->seg->shutdown_flag) {
        return SHM_ERR_SHUTDOWN;
    }

    shm_ring_t *ring = NULL;
    sem_t *sem_empty = NULL;
    sem_t *sem_full = NULL;
    sem_t *sem_mutex = NULL;
    select_ring_and_sems(ch, dir, &ring, &sem_empty, &sem_full, &sem_mutex);

    /* Wait for an empty slot */
    if (ipc_sem_wait_ms(sem_empty, timeout_ms, &ch->seg->shutdown_flag) != 0) {
        if (ch->seg->shutdown_flag) {
            return SHM_ERR_SHUTDOWN;
        }
        if (errno == ETIMEDOUT) {
            return SHM_ERR_TIMEOUT;
        }
        return SHM_ERR_SYS;
    }

    if (ch->seg->shutdown_flag) {
        sem_post(sem_empty);
        return SHM_ERR_SHUTDOWN;
    }

    /* Acquire exclusive ring mutex */
    if (ipc_sem_wait_ms(sem_mutex, -1, &ch->seg->shutdown_flag) != 0) {
        sem_post(sem_empty);
        return ch->seg->shutdown_flag ? SHM_ERR_SHUTDOWN : SHM_ERR_SYS;
    }

    /* Prepare message directly inside the target ring slot */
    shm_message_t *slot = &ring->slots[ring->head];
    memset(slot, 0, sizeof(*slot));
    slot->seq = seq;
    slot->sender_pid = (int32_t)getpid();
    slot->type = (uint32_t)type;
    slot->length = (uint32_t)len;
    slot->timestamp_ns = ipc_now_ns();
    if (len > 0) {
        memcpy(slot->payload, data, len);
    }
    slot->payload[len] = '\0';
    slot->checksum = shm_message_checksum(slot);

    ring->head = (ring->head + 1U) % SHM_RING_CAPACITY;
    ring->count++;

    if (dir == SHM_DIR_ACK) {
        ch->seg->total_ack_sent++;
    } else {
        ch->seg->total_req_sent++;
    }

    sem_post(sem_mutex);
    sem_post(sem_full);

    return SHM_OK;
}

/*
 * Dequeue a message from the selected ring buffer and verify its CRC32 checksum.
 */
int
shm_channel_recv(shm_channel_t *ch, shm_dir_t dir,
                 shm_message_t *out_msg, int timeout_ms)
{
    if (ch == NULL || ch->seg == NULL || out_msg == NULL) {
        return SHM_ERR_INVALID;
    }

    shm_ring_t *ring = NULL;
    sem_t *sem_empty = NULL;
    sem_t *sem_full = NULL;
    sem_t *sem_mutex = NULL;
    select_ring_and_sems(ch, dir, &ring, &sem_empty, &sem_full, &sem_mutex);

    /* Wait for an available item */
    if (ipc_sem_wait_ms(sem_full, timeout_ms, &ch->seg->shutdown_flag) != 0) {
        if (ch->seg->shutdown_flag) {
            return SHM_ERR_SHUTDOWN;
        }
        if (errno == ETIMEDOUT) {
            return SHM_ERR_TIMEOUT;
        }
        return SHM_ERR_SYS;
    }

    /* Acquire exclusive ring mutex */
    if (ipc_sem_wait_ms(sem_mutex, -1, NULL) != 0) {
        sem_post(sem_full);
        return SHM_ERR_SYS;
    }

    /* Handle shutdown wake-up when ring is actually empty */
    if (ring->count == 0U) {
        sem_post(sem_mutex);
        return SHM_ERR_SHUTDOWN;
    }

    /* Copy out message from tail slot */
    *out_msg = ring->slots[ring->tail];
    ring->tail = (ring->tail + 1U) % SHM_RING_CAPACITY;
    ring->count--;

    sem_post(sem_mutex);
    sem_post(sem_empty);

    /* Guarantee null termination before checksum verification */
    if (out_msg->length >= SHM_MAX_PAYLOAD) {
        return SHM_ERR_PROTO;
    }
    out_msg->payload[out_msg->length] = '\0';

    uint32_t expected_crc = shm_message_checksum(out_msg);
    if (expected_crc != out_msg->checksum) {
        return SHM_ERR_CHECKSUM;
    }

    return SHM_OK;
}

/*
 * Broadcast shutdown to any blocked peer processes.
 */
void
shm_channel_request_shutdown(shm_channel_t *ch)
{
    if (ch == NULL || ch->seg == NULL) {
        return;
    }
    __atomic_store_n(&ch->seg->shutdown_flag, 1, __ATOMIC_RELEASE);

    /* Wake up any peer waiting on empty/full semaphores */
    if (ch->req_empty != SEM_FAILED) sem_post(ch->req_empty);
    if (ch->req_full  != SEM_FAILED) sem_post(ch->req_full);
    if (ch->ack_empty != SEM_FAILED) sem_post(ch->ack_empty);
    if (ch->ack_full  != SEM_FAILED) sem_post(ch->ack_full);
}

/*
 * Close all semaphore descriptors and unmap the shared memory segment.
 */
void
shm_channel_close(shm_channel_t *ch)
{
    if (ch == NULL) {
        return;
    }

    if (ch->req_empty != SEM_FAILED) { sem_close(ch->req_empty); ch->req_empty = SEM_FAILED; }
    if (ch->req_full  != SEM_FAILED) { sem_close(ch->req_full);  ch->req_full  = SEM_FAILED; }
    if (ch->req_mutex != SEM_FAILED) { sem_close(ch->req_mutex); ch->req_mutex = SEM_FAILED; }
    if (ch->ack_empty != SEM_FAILED) { sem_close(ch->ack_empty); ch->ack_empty = SEM_FAILED; }
    if (ch->ack_full  != SEM_FAILED) { sem_close(ch->ack_full);  ch->ack_full  = SEM_FAILED; }
    if (ch->ack_mutex != SEM_FAILED) { sem_close(ch->ack_mutex); ch->ack_mutex = SEM_FAILED; }

    if (ch->seg != NULL) {
        munmap(ch->seg, sizeof(shm_segment_t));
        ch->seg = NULL;
    }
    if (ch->shm_fd >= 0) {
        close(ch->shm_fd);
        ch->shm_fd = -1;
    }
}

/*
 * Unlink all named POSIX IPC objects associated with the prefix.
 */
int
shm_channel_destroy(const char *prefix)
{
    shm_channel_t tmp;
    reset_channel_handle(&tmp);
    if (build_ipc_names(&tmp, prefix) != SHM_OK) {
        return SHM_ERR_INVALID;
    }

    int err = 0;
    if (shm_unlink(tmp.shm_name) != 0 && errno != ENOENT) err = 1;
    if (sem_unlink(tmp.req_empty_name) != 0 && errno != ENOENT) err = 1;
    if (sem_unlink(tmp.req_full_name)  != 0 && errno != ENOENT) err = 1;
    if (sem_unlink(tmp.req_mutex_name) != 0 && errno != ENOENT) err = 1;
    if (sem_unlink(tmp.ack_empty_name) != 0 && errno != ENOENT) err = 1;
    if (sem_unlink(tmp.ack_full_name)  != 0 && errno != ENOENT) err = 1;
    if (sem_unlink(tmp.ack_mutex_name) != 0 && errno != ENOENT) err = 1;

    return err ? SHM_ERR_SYS : SHM_OK;
}

const char *
shm_msg_type_str(shm_msg_type_t type)
{
    switch (type) {
    case MSG_DATA: return "DATA";
    case MSG_PING: return "PING";
    case MSG_ACK:  return "ACK";
    case MSG_QUIT: return "QUIT";
    default:       return "UNKNOWN";
    }
}

const char *
shm_err_str(int err_code)
{
    switch (err_code) {
    case SHM_OK:           return "Success";
    case SHM_ERR_INVALID:  return "Invalid argument";
    case SHM_ERR_SYS:      return "System error";
    case SHM_ERR_TIMEOUT:  return "Operation timed out";
    case SHM_ERR_SHUTDOWN: return "Channel shutdown requested";
    case SHM_ERR_CHECKSUM: return "CRC32 checksum mismatch";
    case SHM_ERR_PROTO:    return "Protocol mismatch";
    default:               return "Unknown error";
    }
}
