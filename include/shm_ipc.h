/*
 * Final Project: Processes Communication via Shared Memory (POSIX IPC in C)
 *
 * shm_ipc.h - Core protocol definitions, shared memory ring buffer layout,
 *             semaphore synchronization structures, and channel APIs.
 */

#ifndef SHM_IPC_H
#define SHM_IPC_H

#include <stddef.h>
#include <stdint.h>
#include <signal.h>
#include <semaphore.h>
#include <sys/types.h>

/* Protocol identification and sizing constants */
#define SHM_IPC_MAGIC       0x53484D31U /* "SHM1" */
#define SHM_IPC_VERSION     1U
#define SHM_RING_CAPACITY   16U
#define SHM_MAX_PAYLOAD     256U
#define SHM_DEFAULT_PREFIX  "ipc_demo"
#define SHM_NAME_MAX        128U

/* Return status codes for IPC operations */
#define SHM_OK               0
#define SHM_ERR_INVALID     -1
#define SHM_ERR_SYS         -2
#define SHM_ERR_TIMEOUT     -3
#define SHM_ERR_SHUTDOWN    -4
#define SHM_ERR_CHECKSUM    -5
#define SHM_ERR_PROTO       -6

/* Message types exchanged between processes */
typedef enum {
    MSG_DATA = 1,   /* Regular data payload */
    MSG_PING = 2,   /* Liveness / ping request */
    MSG_ACK  = 3,   /* Acknowledgement / reply from receiver */
    MSG_QUIT = 4    /* Graceful end-of-stream marker */
} shm_msg_type_t;

/* Communication direction across the dual-ring shared memory segment */
typedef enum {
    SHM_DIR_REQ = 0, /* Writer -> Reader (forward channel) */
    SHM_DIR_ACK = 1  /* Reader -> Writer (reply/ACK channel) */
} shm_dir_t;

/*
 * Single fixed-size message slot stored inside a shared-memory ring buffer.
 * Protected by CRC32 checksum over header metadata and payload bytes.
 */
typedef struct {
    uint32_t seq;                       /* Monotonic sequence number */
    int32_t  sender_pid;                /* PID of sending process */
    uint32_t type;                      /* Message type (shm_msg_type_t) */
    uint32_t length;                    /* Payload length in bytes */
    uint32_t checksum;                  /* CRC32 integrity checksum */
    uint64_t timestamp_ns;              /* Send timestamp in nanoseconds */
    char     payload[SHM_MAX_PAYLOAD];  /* Null-terminated payload buffer */
} shm_message_t;

/*
 * Bounded FIFO ring buffer stored directly in shared memory.
 */
typedef struct {
    uint32_t      head;                     /* Next write index */
    uint32_t      tail;                     /* Next read index */
    uint32_t      count;                    /* Current occupancy */
    shm_message_t slots[SHM_RING_CAPACITY]; /* Circular message array */
} shm_ring_t;

/*
 * Root structure mapped into POSIX shared memory by both processes.
 * Contains protocol header, shutdown coordination flag, and dual ring buffers.
 */
typedef struct {
    uint32_t              magic;         /* Must equal SHM_IPC_MAGIC */
    uint32_t              version;       /* Must equal SHM_IPC_VERSION */
    int32_t               creator_pid;   /* PID that created the segment */
    volatile sig_atomic_t shutdown_flag; /* Non-zero when shutdown requested */
    uint64_t              total_req_sent;
    uint64_t              total_ack_sent;
    shm_ring_t            req_ring;      /* Forward ring: Process A -> Process B */
    shm_ring_t            ack_ring;      /* Reply ring:   Process B -> Process A */
} shm_segment_t;

/*
 * Per-process handle encapsulating the mapped segment and POSIX named semaphores.
 */
typedef struct {
    int            shm_fd;
    shm_segment_t *seg;
    int            is_owner;
    char           prefix[64];
    char           shm_name[SHM_NAME_MAX];

    /* Forward channel (req_ring) semaphores */
    sem_t         *req_empty;
    sem_t         *req_full;
    sem_t         *req_mutex;
    char           req_empty_name[SHM_NAME_MAX];
    char           req_full_name[SHM_NAME_MAX];
    char           req_mutex_name[SHM_NAME_MAX];

    /* Reply channel (ack_ring) semaphores */
    sem_t         *ack_empty;
    sem_t         *ack_full;
    sem_t         *ack_mutex;
    char           ack_empty_name[SHM_NAME_MAX];
    char           ack_full_name[SHM_NAME_MAX];
    char           ack_mutex_name[SHM_NAME_MAX];
} shm_channel_t;

/*
 * Create and initialize a new POSIX shared memory IPC channel and its semaphores.
 * Removes any stale IPC objects with the same prefix prior to creation.
 * Returns SHM_OK on success, or negative SHM_ERR_* code on failure.
 */
int shm_channel_create(shm_channel_t *ch, const char *prefix);

/*
 * Open an existing POSIX shared memory IPC channel created by another process.
 * Retries up to timeout_ms milliseconds if the creator has not initialized it yet
 * (pass timeout_ms <= 0 for immediate single attempt).
 * Returns SHM_OK on success, or negative SHM_ERR_* code on failure.
 */
int shm_channel_open(shm_channel_t *ch, const char *prefix, int timeout_ms);

/*
 * Send a message into the specified ring direction (SHM_DIR_REQ or SHM_DIR_ACK).
 * Computes CRC32 checksum and timestamps the message automatically.
 * Blocks up to timeout_ms (or indefinitely if timeout_ms < 0) if the ring is full.
 * Returns SHM_OK on success, SHM_ERR_TIMEOUT on timeout, SHM_ERR_SHUTDOWN if aborted.
 */
int shm_channel_send(shm_channel_t *ch, shm_dir_t dir, shm_msg_type_t type,
                     uint32_t seq, const void *data, size_t len, int timeout_ms);

/*
 * Receive a message from the specified ring direction (SHM_DIR_REQ or SHM_DIR_ACK).
 * Verifies the CRC32 checksum of the received message.
 * Blocks up to timeout_ms (or indefinitely if timeout_ms < 0) if the ring is empty.
 * Returns SHM_OK on success, SHM_ERR_CHECKSUM if corrupted, SHM_ERR_TIMEOUT on timeout.
 */
int shm_channel_recv(shm_channel_t *ch, shm_dir_t dir,
                     shm_message_t *out_msg, int timeout_ms);

/*
 * Signal shutdown in the shared segment so waiting peers can exit cleanly.
 */
void shm_channel_request_shutdown(shm_channel_t *ch);

/*
 * Unmap shared memory and close semaphore descriptors for the calling process.
 * Does NOT unlink the underlying named objects (call shm_channel_destroy for that).
 */
void shm_channel_close(shm_channel_t *ch);

/*
 * Unlink all POSIX shared memory and named semaphore objects for the given prefix.
 * Returns SHM_OK on success, or SHM_ERR_SYS if unlinking fails.
 */
int shm_channel_destroy(const char *prefix);

/*
 * Compute CRC32 checksum over an shm_message_t (excluding its checksum field).
 */
uint32_t shm_message_checksum(const shm_message_t *msg);

/*
 * Return a human-readable string describing a message type.
 */
const char *shm_msg_type_str(shm_msg_type_t type);

/*
 * Return a human-readable string describing a SHM_ERR_* status code.
 */
const char *shm_err_str(int err_code);

#endif /* SHM_IPC_H */
