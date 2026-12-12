/*
 * Final Project: Processes Communication via Shared Memory (POSIX IPC in C)
 *
 * reader.c - Process B (Consumer / Receiver).
 *            Attaches to an existing POSIX shared memory channel, receives
 *            messages from Process A (shm_writer), verifies CRC32 integrity,
 *            and optionally sends ACK replies back in bidirectional mode.
 */

#include "shm_ipc.h"
#include "ipc_utils.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static volatile sig_atomic_t g_stop = 0;

static void
on_signal(int sig)
{
    (void)sig;
    g_stop = 1;
}

static void
print_usage(const char *prog)
{
    fprintf(stderr,
            "Usage: %s [options]\n"
            "Options:\n"
            "  -p <prefix>   IPC object prefix (default: %s)\n"
            "  -w <ms>       Wait up to <ms> for writer to create channel (default: 5000)\n"
            "  -t <ms>       Receive timeout in ms (-1 for infinite, default: 10000)\n"
            "  -n <max>      Stop after receiving <max> DATA messages (default: 0 = until QUIT)\n"
            "  -b            Bidirectional mode (send ACK back to writer)\n"
            "  -k            Keep shared memory objects (do not unlink on exit)\n"
            "  -q            Quiet mode (print summary only)\n"
            "  -h            Show this help message\n",
            prog, SHM_DEFAULT_PREFIX);
}

int
main(int argc, char *argv[])
{
    const char *prefix = SHM_DEFAULT_PREFIX;
    int wait_ms = 5000;
    int timeout_ms = 10000;
    int max_msgs = 0;
    int bidir = 0;
    int keep_shm = 0;
    int quiet = 0;

    int opt;
    while ((opt = getopt(argc, argv, "p:w:t:n:bkqh")) != -1) {
        switch (opt) {
        case 'p':
            prefix = optarg;
            break;
        case 'w':
            wait_ms = atoi(optarg);
            if (wait_ms < 0) wait_ms = 0;
            break;
        case 't':
            timeout_ms = atoi(optarg);
            break;
        case 'n':
            max_msgs = atoi(optarg);
            if (max_msgs < 0) max_msgs = 0;
            break;
        case 'b':
            bidir = 1;
            break;
        case 'k':
            keep_shm = 1;
            break;
        case 'q':
            quiet = 1;
            break;
        case 'h':
            print_usage(argv[0]);
            return EXIT_SUCCESS;
        default:
            print_usage(argv[0]);
            return EXIT_FAILURE;
        }
    }

    if (ipc_install_signal_handlers(on_signal) != 0) {
        perror("sigaction");
        return EXIT_FAILURE;
    }

    shm_channel_t ch;
    int rc = shm_channel_open(&ch, prefix, wait_ms);
    if (rc != SHM_OK) {
        fprintf(stderr, "[Reader pid=%d] shm_channel_open('%s') failed: %s (%s)\n",
                (int)getpid(), prefix, shm_err_str(rc), strerror(errno));
        return EXIT_FAILURE;
    }

    printf("[Reader pid=%d] Connected to '%s' (creator_pid=%d, bidir=%s)\n",
           (int)getpid(), ch.shm_name, (int)ch.seg->creator_pid, bidir ? "yes" : "no");

    int exit_code = EXIT_SUCCESS;
    int received_data = 0;
    int crc_errors = 0;

    while (!g_stop) {
        shm_message_t msg;
        rc = shm_channel_recv(&ch, SHM_DIR_REQ, &msg, timeout_ms);
        if (rc == SHM_ERR_SHUTDOWN) {
            printf("[Reader pid=%d] Peer requested shutdown.\n", (int)getpid());
            break;
        }
        if (rc == SHM_ERR_CHECKSUM) {
            fprintf(stderr, "[Reader pid=%d] WARNING: CRC32 checksum mismatch!\n", (int)getpid());
            crc_errors++;
            exit_code = EXIT_FAILURE;
            continue;
        }
        if (rc != SHM_OK) {
            fprintf(stderr, "[Reader pid=%d] recv error: %s\n", (int)getpid(), shm_err_str(rc));
            exit_code = EXIT_FAILURE;
            break;
        }

        if (!quiet) {
            printf("[Reader pid=%d] <- %s seq=%u from pid=%d (crc=0x%08x OK) | \"%s\"\n",
                   (int)getpid(),
                   shm_msg_type_str((shm_msg_type_t)msg.type),
                   msg.seq,
                   (int)msg.sender_pid,
                   msg.checksum,
                   msg.payload);
        }

        if (bidir) {
            char ack_buf[SHM_MAX_PAYLOAD];
            snprintf(ack_buf, sizeof(ack_buf), "ACK seq=%u (%s)",
                     msg.seq, shm_msg_type_str((shm_msg_type_t)msg.type));
            int ack_rc = shm_channel_send(&ch, SHM_DIR_ACK, MSG_ACK,
                                          msg.seq, ack_buf, strlen(ack_buf), timeout_ms);
            if (ack_rc != SHM_OK && ack_rc != SHM_ERR_SHUTDOWN) {
                fprintf(stderr, "[Reader pid=%d] Failed to send ACK: %s\n",
                        (int)getpid(), shm_err_str(ack_rc));
                exit_code = EXIT_FAILURE;
                break;
            }
        }

        if (msg.type == MSG_QUIT) {
            printf("[Reader pid=%d] Received QUIT marker. Total DATA messages: %d, CRC errors: %d\n",
                   (int)getpid(), received_data, crc_errors);
            break;
        }

        if (msg.type == MSG_DATA || msg.type == MSG_PING) {
            received_data++;
            if (max_msgs > 0 && received_data >= max_msgs) {
                printf("[Reader pid=%d] Reached target count (%d).\n", (int)getpid(), max_msgs);
                break;
            }
        }
    }

    if (g_stop) {
        printf("\n[Reader pid=%d] Signal received, requesting shutdown...\n", (int)getpid());
        shm_channel_request_shutdown(&ch);
    }

    char prefix_copy[64];
    snprintf(prefix_copy, sizeof(prefix_copy), "%s", ch.prefix);
    shm_channel_close(&ch);

    if (!keep_shm) {
        shm_channel_destroy(prefix_copy);
        printf("[Reader pid=%d] Cleaned up shared memory objects for '%s'.\n",
               (int)getpid(), prefix_copy);
    }

    return exit_code;
}
