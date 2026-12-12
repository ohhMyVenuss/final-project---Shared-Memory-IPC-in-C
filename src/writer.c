/*
 * Final Project: Processes Communication via Shared Memory (POSIX IPC in C)
 *
 * writer.c - Process A (Producer / Sender).
 *            Creates a POSIX shared memory channel and sends structured,
 *            CRC32-protected messages to Process B (shm_reader).
 *            Supports batch mode, single-message mode, interactive chat mode,
 *            and bidirectional Request-ACK mode.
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
            "  -m <text>     Send a single message and exit\n"
            "  -n <count>    Send <count> numbered messages (default: 5)\n"
            "  -i            Interactive mode (read lines from stdin; 'quit' to exit)\n"
            "  -b            Bidirectional mode (wait for ACK from reader with RTT)\n"
            "  -d <ms>       Delay in milliseconds between batch messages (default: 0)\n"
            "  -t <ms>       Send/ACK timeout in ms (-1 for infinite, default: 10000)\n"
            "  -U            Unlink/destroy shared memory on normal exit\n"
            "  -h            Show this help message\n",
            prog, SHM_DEFAULT_PREFIX);
}

static int
wait_for_ack(shm_channel_t *ch, uint32_t expected_seq, uint64_t sent_ns, int timeout_ms)
{
    shm_message_t ack;
    int rc = shm_channel_recv(ch, SHM_DIR_ACK, &ack, timeout_ms);
    if (rc != SHM_OK) {
        fprintf(stderr, "[Writer pid=%d] Failed waiting for ACK seq=%u: %s\n",
                (int)getpid(), expected_seq, shm_err_str(rc));
        return rc;
    }

    uint64_t now_ns = ipc_now_ns();
    double rtt_us = (now_ns >= sent_ns) ? (double)(now_ns - sent_ns) / 1000.0 : 0.0;

    printf("[Writer pid=%d] <- ACK seq=%u from reader pid=%d | payload=\"%s\" | RTT=%.2f us\n",
           (int)getpid(), ack.seq, (int)ack.sender_pid, ack.payload, rtt_us);
    return SHM_OK;
}

int
main(int argc, char *argv[])
{
    const char *prefix = SHM_DEFAULT_PREFIX;
    const char *single_msg = NULL;
    int count = 5;
    int interactive = 0;
    int bidir = 0;
    int delay_ms = 0;
    int timeout_ms = 10000;
    int unlink_on_exit = 0;

    int opt;
    while ((opt = getopt(argc, argv, "p:m:n:ibd:t:Uh")) != -1) {
        switch (opt) {
        case 'p':
            prefix = optarg;
            break;
        case 'm':
            single_msg = optarg;
            break;
        case 'n':
            count = atoi(optarg);
            if (count <= 0) {
                fprintf(stderr, "Invalid message count: %s\n", optarg);
                return EXIT_FAILURE;
            }
            break;
        case 'i':
            interactive = 1;
            break;
        case 'b':
            bidir = 1;
            break;
        case 'd':
            delay_ms = atoi(optarg);
            if (delay_ms < 0) delay_ms = 0;
            break;
        case 't':
            timeout_ms = atoi(optarg);
            break;
        case 'U':
            unlink_on_exit = 1;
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
    int rc = shm_channel_create(&ch, prefix);
    if (rc != SHM_OK) {
        fprintf(stderr, "[Writer pid=%d] shm_channel_create('%s') failed: %s (%s)\n",
                (int)getpid(), prefix, shm_err_str(rc), strerror(errno));
        return EXIT_FAILURE;
    }

    printf("[Writer pid=%d] Created shared memory '%s' (ring_cap=%u, bidir=%s)\n",
           (int)getpid(), ch.shm_name, SHM_RING_CAPACITY, bidir ? "yes" : "no");

    int exit_code = EXIT_SUCCESS;
    uint32_t seq = 1U;

    if (interactive) {
        printf("[Writer pid=%d] Interactive mode. Type messages and press Enter ('quit' or Ctrl+D to exit):\n",
               (int)getpid());
        char line[SHM_MAX_PAYLOAD];
        while (!g_stop) {
            printf("msg[%u]> ", seq);
            fflush(stdout);
            if (fgets(line, sizeof(line), stdin) == NULL) {
                break;
            }
            size_t len = strlen(line);
            if (len > 0 && line[len - 1] == '\n') {
                line[--len] = '\0';
            }
            if (strcmp(line, "quit") == 0 || strcmp(line, "exit") == 0) {
                break;
            }
            if (len == 0) {
                continue;
            }

            uint64_t t0 = ipc_now_ns();
            rc = shm_channel_send(&ch, SHM_DIR_REQ, MSG_DATA, seq, line, len, timeout_ms);
            if (rc != SHM_OK) {
                fprintf(stderr, "[Writer pid=%d] send failed: %s\n", (int)getpid(), shm_err_str(rc));
                exit_code = EXIT_FAILURE;
                break;
            }
            printf("[Writer pid=%d] -> Sent seq=%u (%zu bytes)\n", (int)getpid(), seq, len);

            if (bidir) {
                if (wait_for_ack(&ch, seq, t0, timeout_ms) != SHM_OK) {
                    exit_code = EXIT_FAILURE;
                    break;
                }
            }
            seq++;
        }
    } else if (single_msg != NULL) {
        size_t len = strlen(single_msg);
        if (len >= SHM_MAX_PAYLOAD) {
            len = SHM_MAX_PAYLOAD - 1U;
        }
        uint64_t t0 = ipc_now_ns();
        rc = shm_channel_send(&ch, SHM_DIR_REQ, MSG_DATA, seq, single_msg, len, timeout_ms);
        if (rc != SHM_OK) {
            fprintf(stderr, "[Writer pid=%d] send failed: %s\n", (int)getpid(), shm_err_str(rc));
            exit_code = EXIT_FAILURE;
        } else {
            printf("[Writer pid=%d] -> Sent seq=%u payload=\"%.*s\"\n",
                   (int)getpid(), seq, (int)len, single_msg);
            if (bidir) {
                if (wait_for_ack(&ch, seq, t0, timeout_ms) != SHM_OK) {
                    exit_code = EXIT_FAILURE;
                }
            }
            seq++;
        }
    } else {
        for (int i = 0; i < count && !g_stop; i++) {
            char buf[SHM_MAX_PAYLOAD];
            int n = snprintf(buf, sizeof(buf), "Message #%d from writer pid=%d", i + 1, (int)getpid());
            if (n < 0) n = 0;
            size_t len = (size_t)n;
            if (len >= SHM_MAX_PAYLOAD) len = SHM_MAX_PAYLOAD - 1U;

            uint64_t t0 = ipc_now_ns();
            rc = shm_channel_send(&ch, SHM_DIR_REQ, MSG_DATA, seq, buf, len, timeout_ms);
            if (rc != SHM_OK) {
                fprintf(stderr, "[Writer pid=%d] send seq=%u failed: %s\n",
                        (int)getpid(), seq, shm_err_str(rc));
                exit_code = EXIT_FAILURE;
                break;
            }
            printf("[Writer pid=%d] -> Sent seq=%u payload=\"%s\"\n", (int)getpid(), seq, buf);

            if (bidir) {
                if (wait_for_ack(&ch, seq, t0, timeout_ms) != SHM_OK) {
                    exit_code = EXIT_FAILURE;
                    break;
                }
            }
            seq++;
            if (delay_ms > 0 && i + 1 < count) {
                ipc_sleep_ms(delay_ms);
            }
        }
    }

    if (g_stop) {
        printf("\n[Writer pid=%d] Signal received, shutting down...\n", (int)getpid());
        shm_channel_request_shutdown(&ch);
        unlink_on_exit = 1;
    } else if (exit_code == EXIT_SUCCESS) {
        const char *bye = "END_OF_STREAM";
        rc = shm_channel_send(&ch, SHM_DIR_REQ, MSG_QUIT, seq, bye, strlen(bye), timeout_ms);
        if (rc == SHM_OK) {
            printf("[Writer pid=%d] -> Sent QUIT marker (seq=%u)\n", (int)getpid(), seq);
            if (bidir) {
                (void)wait_for_ack(&ch, seq, ipc_now_ns(), timeout_ms);
            }
        }
    }

    char prefix_copy[64];
    snprintf(prefix_copy, sizeof(prefix_copy), "%s", ch.prefix);
    shm_channel_close(&ch);

    if (unlink_on_exit) {
        shm_channel_destroy(prefix_copy);
        printf("[Writer pid=%d] Unlinked shared memory objects for '%s'.\n",
               (int)getpid(), prefix_copy);
    }

    return exit_code;
}
