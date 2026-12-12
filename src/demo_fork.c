/*
 * Final Project: Processes Communication via Shared Memory (POSIX IPC in C)
 *
 * demo_fork.c - Single-command parent-child demonstration using fork(2).
 *               Illustrates two distinct OS processes (Parent and Child)
 *               exchanging bidirectional messages & ACKs via shared memory,
 *               measuring round-trip latency and validating CRC32 checksums.
 */

#include "shm_ipc.h"
#include "ipc_utils.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

static void
print_usage(const char *prog)
{
    fprintf(stderr,
            "Usage: %s [-n count] [-p prefix]\n"
            "  -n <count>   Number of messages to exchange (default: 10)\n"
            "  -p <prefix>  Shared memory prefix (default: auto PID-based)\n"
            "  -h           Show help\n",
            prog);
}

static int
run_child_receiver(const char *prefix, int count)
{
    shm_channel_t ch;
    int rc = shm_channel_open(&ch, prefix, 5000);
    if (rc != SHM_OK) {
        fprintf(stderr, "[Child pid=%d] shm_channel_open failed: %s\n",
                (int)getpid(), shm_err_str(rc));
        return EXIT_FAILURE;
    }

    printf("[Child pid=%d] Attached to shared memory '%s'\n", (int)getpid(), ch.shm_name);

    int received = 0;
    while (1) {
        shm_message_t msg;
        rc = shm_channel_recv(&ch, SHM_DIR_REQ, &msg, 5000);
        if (rc != SHM_OK) {
            fprintf(stderr, "[Child pid=%d] recv failed: %s\n", (int)getpid(), shm_err_str(rc));
            shm_channel_close(&ch);
            return EXIT_FAILURE;
        }

        printf("[Child pid=%d] <- Received %s seq=%u from parent pid=%d: \"%s\"\n",
               (int)getpid(), shm_msg_type_str((shm_msg_type_t)msg.type),
               msg.seq, (int)msg.sender_pid, msg.payload);

        char ack_text[SHM_MAX_PAYLOAD];
        snprintf(ack_text, sizeof(ack_text), "ACK for seq=%u (len=%u)", msg.seq, msg.length);
        rc = shm_channel_send(&ch, SHM_DIR_ACK, MSG_ACK, msg.seq,
                              ack_text, strlen(ack_text), 5000);
        if (rc != SHM_OK) {
            fprintf(stderr, "[Child pid=%d] ACK send failed: %s\n", (int)getpid(), shm_err_str(rc));
            shm_channel_close(&ch);
            return EXIT_FAILURE;
        }

        if (msg.type == MSG_QUIT) {
            break;
        }
        received++;
    }

    printf("[Child pid=%d] Finished (%d/%d messages acknowledged).\n",
           (int)getpid(), received, count);
    shm_channel_close(&ch);
    return (received == count) ? EXIT_SUCCESS : EXIT_FAILURE;
}

int
main(int argc, char *argv[])
{
    int count = 10;
    char prefix_buf[64];
    snprintf(prefix_buf, sizeof(prefix_buf), "fork_demo_%d", (int)getpid());
    const char *prefix = prefix_buf;

    int opt;
    while ((opt = getopt(argc, argv, "n:p:h")) != -1) {
        switch (opt) {
        case 'n':
            count = atoi(optarg);
            if (count <= 0) {
                fprintf(stderr, "Invalid count: %s\n", optarg);
                return EXIT_FAILURE;
            }
            break;
        case 'p':
            prefix = optarg;
            break;
        case 'h':
            print_usage(argv[0]);
            return EXIT_SUCCESS;
        default:
            print_usage(argv[0]);
            return EXIT_FAILURE;
        }
    }

    shm_channel_t ch;
    int rc = shm_channel_create(&ch, prefix);
    if (rc != SHM_OK) {
        fprintf(stderr, "[Parent pid=%d] shm_channel_create failed: %s (%s)\n",
                (int)getpid(), shm_err_str(rc), strerror(errno));
        return EXIT_FAILURE;
    }

    printf("[Parent pid=%d] Created shared memory '%s'. Forking child...\n",
           (int)getpid(), ch.shm_name);

    pid_t pid = fork();
    if (pid < 0) {
        perror("fork");
        shm_channel_close(&ch);
        shm_channel_destroy(prefix);
        return EXIT_FAILURE;
    }

    if (pid == 0) {
        /* Child closes parent's handle descriptors before re-opening cleanly as consumer */
        shm_channel_close(&ch);
        int child_rc = run_child_receiver(prefix, count);
        fflush(stdout);
        fflush(stderr);
        _exit(child_rc);
    }

    double total_rtt_us = 0.0;
    int exit_code = EXIT_SUCCESS;

    for (int i = 1; i <= count; i++) {
        char payload[SHM_MAX_PAYLOAD];
        snprintf(payload, sizeof(payload), "Task payload #%d from parent pid=%d", i, (int)getpid());

        uint64_t t0 = ipc_now_ns();
        rc = shm_channel_send(&ch, SHM_DIR_REQ, MSG_DATA, (uint32_t)i,
                              payload, strlen(payload), 5000);
        if (rc != SHM_OK) {
            fprintf(stderr, "[Parent pid=%d] send failed: %s\n", (int)getpid(), shm_err_str(rc));
            exit_code = EXIT_FAILURE;
            break;
        }

        shm_message_t ack;
        rc = shm_channel_recv(&ch, SHM_DIR_ACK, &ack, 5000);
        if (rc != SHM_OK) {
            fprintf(stderr, "[Parent pid=%d] recv ACK failed: %s\n", (int)getpid(), shm_err_str(rc));
            exit_code = EXIT_FAILURE;
            break;
        }

        uint64_t t1 = ipc_now_ns();
        double rtt_us = (t1 >= t0) ? (double)(t1 - t0) / 1000.0 : 0.0;
        total_rtt_us += rtt_us;

        printf("[Parent pid=%d] -> Sent seq=%d | <- %s from child pid=%d (RTT=%.2f us)\n",
               (int)getpid(), i, ack.payload, (int)ack.sender_pid, rtt_us);
    }

    if (exit_code == EXIT_SUCCESS) {
        const char *quit_msg = "SHUTDOWN";
        rc = shm_channel_send(&ch, SHM_DIR_REQ, MSG_QUIT, (uint32_t)(count + 1),
                              quit_msg, strlen(quit_msg), 5000);
        if (rc == SHM_OK) {
            shm_message_t ack;
            (void)shm_channel_recv(&ch, SHM_DIR_ACK, &ack, 5000);
        }
    } else {
        shm_channel_request_shutdown(&ch);
    }

    int status = 0;
    if (waitpid(pid, &status, 0) < 0) {
        perror("waitpid");
        exit_code = EXIT_FAILURE;
    } else if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        fprintf(stderr, "[Parent pid=%d] Child process exited abnormally\n", (int)getpid());
        exit_code = EXIT_FAILURE;
    }

    if (exit_code == EXIT_SUCCESS) {
        printf("[Parent pid=%d] Summary: %d messages exchanged, avg RTT = %.2f us\n",
               (int)getpid(), count, total_rtt_us / (double)count);
    }

    shm_channel_close(&ch);
    shm_channel_destroy(prefix);
    return exit_code;
}
