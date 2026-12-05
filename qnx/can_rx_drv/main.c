#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

#include <sys/neutrino.h>

#include "../common/can_ipc.h"

#define DEFAULT_SERIAL_DEV "/dev/serusb1"
#define LINE_BUF_MAX       128

static volatile sig_atomic_t g_running = 1;

static void on_signal(int sig) {
    (void)sig;
    g_running = 0;
}

static uint64_t now_monotonic_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

static int hex_val(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
    if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
    return -1;
}

/*
 * Parse standard 11-bit SLCAN frame:
 *   t<III><L><DD...>  (e.g. t12381122334455667788)
 * Returns 0 on success, -1 on invalid/ignored line.
 */
static int parse_slcan_line(const char *line, can_frame_msg_t *out) {
    size_t len = strlen(line);
    if (len < 5) {
        return -1;
    }

    if (line[0] != 't') {
        return -1;
    }

    int h0 = hex_val(line[1]);
    int h1 = hex_val(line[2]);
    int h2 = hex_val(line[3]);
    int dlc = hex_val(line[4]);
    if (h0 < 0 || h1 < 0 || h2 < 0 || dlc < 0 || dlc > 8) {
        return -1;
    }

    if (len < (size_t)(5 + dlc * 2)) {
        return -1;
    }

    memset(out, 0, sizeof(*out));
    out->type   = MSG_CAN_FRAME;
    out->can_id = (uint32_t)((h0 << 8) | (h1 << 4) | h2);
    out->dlc    = (uint8_t)dlc;

    for (int i = 0; i < dlc; i++) {
        int hi = hex_val(line[5 + i * 2]);
        int lo = hex_val(line[5 + i * 2 + 1]);
        if (hi < 0 || lo < 0) {
            return -1;
        }
        out->data[i] = (uint8_t)((hi << 4) | lo);
    }

    out->rx_ns = now_monotonic_ns();
    return 0;
}

static int open_slcan_port(const char *dev_path) {
    int fd = open(dev_path, O_RDWR | O_NOCTTY);
    if (fd < 0) {
        perror("open serial");
        return -1;
    }

    struct termios tio;
    if (tcgetattr(fd, &tio) == 0) {
        cfmakeraw(&tio);
        cfsetispeed(&tio, B115200);
        cfsetospeed(&tio, B115200);
        tio.c_cc[VMIN]  = 1;
        tio.c_cc[VTIME] = 0;
        tcsetattr(fd, TCSANOW, &tio);
    }

    /* Initialize MKS CANable SLCAN channel at 500 kbps */
    const char *init_cmds[] = { "C\r", "S6\r", "O\r" };
    for (size_t i = 0; i < 3; i++) {
        ssize_t w = write(fd, init_cmds[i], strlen(init_cmds[i]));
        (void)w;
        usleep(20000);
    }
    tcflush(fd, TCIFLUSH);
    return fd;
}

static int connect_guard(void) {
    int fd = -1;
    for (int retry = 0; retry < 50 && g_running; retry++) {
        fd = open(GUARD_DEV_PATH, O_RDWR);
        if (fd >= 0) {
            return fd;
        }
        usleep(50000);
    }
    return -1;
}

int main(int argc, char **argv) {
    const char *serial_dev = (argc > 1) ? argv[1] : DEFAULT_SERIAL_DEV;

    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);

    int guard_fd = connect_guard();
    if (guard_fd < 0) {
        fprintf(stderr, "[can_rx_drv] failed to open %s\n", GUARD_DEV_PATH);
        return EXIT_FAILURE;
    }

    int ser_fd = open_slcan_port(serial_dev);
    if (ser_fd < 0) {
        fprintf(stderr, "[can_rx_drv] failed to open %s\n", serial_dev);
        close(guard_fd);
        return EXIT_FAILURE;
    }

    printf("[can_rx_drv] online pid=%d dev=%s -> %s\n",
           (int)getpid(), serial_dev, GUARD_DEV_PATH);
    fflush(stdout);

    char rx_chunk[64];
    char line[LINE_BUF_MAX];
    size_t line_pos = 0;

    while (g_running) {
        ssize_t n = read(ser_fd, rx_chunk, sizeof(rx_chunk));
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            perror("read serial");
            break;
        }
        if (n == 0) {
            continue;
        }

        for (ssize_t i = 0; i < n; i++) {
            char c = rx_chunk[i];
            if (c == '\r' || c == '\n') {
                if (line_pos > 0) {
                    line[line_pos] = '\0';
                    can_frame_msg_t frame;
                    if (parse_slcan_line(line, &frame) == 0) {
                        guard_reply_t reply;
                        if (MsgSend(guard_fd, &frame, sizeof(frame),
                                    &reply, sizeof(reply)) == -1) {
                            perror("MsgSend(MSG_CAN_FRAME)");
                            close(guard_fd);
                            guard_fd = connect_guard();
                            if (guard_fd < 0) {
                                g_running = 0;
                                break;
                            }
                        }
                    }
                    line_pos = 0;
                }
            } else if (line_pos + 1 < sizeof(line)) {
                line[line_pos++] = c;
            } else {
                line_pos = 0;
            }
        }
    }

    const char *close_cmd = "C\r";
    ssize_t w = write(ser_fd, close_cmd, 2);
    (void)w;
    close(ser_fd);
    close(guard_fd);
    return EXIT_SUCCESS;
}
