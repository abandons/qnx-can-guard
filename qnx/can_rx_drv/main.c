#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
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
#include "../common/slcan_codec.h"

#define DEFAULT_SERIAL_DEV "/dev/serusb1"
#define LINE_BUF_MAX       128
#define HB_INTERVAL_NS     200000000ULL /* 200 ms heartbeat */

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

static void notify_guard_ready(int guard_fd) {
    drv_ready_msg_t msg;
    memset(&msg, 0, sizeof(msg));
    msg.type      = MSG_DRV_READY;
    msg.child_pid = (uint32_t)getpid();
    msg.ready_ns  = now_monotonic_ns();

    guard_reply_t reply;
    if (MsgSend(guard_fd, &msg, sizeof(msg), &reply, sizeof(reply)) == -1) {
        perror("MsgSend(MSG_DRV_READY)");
    }
}

static void send_heartbeat(int hb_fd) {
    if (hb_fd < 0) {
        return;
    }
    const uint8_t beat = 'H';
    ssize_t w = write(hb_fd, &beat, 1);
    (void)w;
}

static void transmit_slcan_reply(int ser_fd, const guard_reply_t *reply) {
    if (!reply->has_tx_frame) {
        return;
    }
    char tx_buf[32];
    int len = slcan_format_frame(reply->tx_can_id, reply->tx_dlc,
                                 reply->tx_data, tx_buf, sizeof(tx_buf));
    if (len > 0) {
        ssize_t w = write(ser_fd, tx_buf, (size_t)len);
        (void)w;
    }
}

int main(int argc, char **argv) {
    const char *serial_dev = (argc > 1) ? argv[1] : DEFAULT_SERIAL_DEV;
    int hb_fd = (argc > 2) ? atoi(argv[2]) : -1;

    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);
    signal(SIGPIPE, SIG_IGN);

    if (hb_fd >= 0) {
        int flags = fcntl(hb_fd, F_GETFL, 0);
        if (flags >= 0) {
            fcntl(hb_fd, F_SETFL, flags | O_NONBLOCK);
        }
    }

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

    /* Report driver ready (Stage 2 latency) and emit initial heartbeat */
    notify_guard_ready(guard_fd);
    send_heartbeat(hb_fd);
    uint64_t last_hb_ns = now_monotonic_ns();

    printf("[can_rx_drv] v2.0 online pid=%d dev=%s hb_fd=%d -> %s\n",
           (int)getpid(), serial_dev, hb_fd, GUARD_DEV_PATH);
    fflush(stdout);

    char rx_chunk[64];
    char line[LINE_BUF_MAX];
    size_t line_pos = 0;

    while (g_running) {
        struct pollfd pfd;
        pfd.fd      = ser_fd;
        pfd.events  = POLLIN;
        pfd.revents = 0;

        int prc = poll(&pfd, 1, 100);
        uint64_t now_ns = now_monotonic_ns();

        if (now_ns >= last_hb_ns && (now_ns - last_hb_ns) >= HB_INTERVAL_NS) {
            send_heartbeat(hb_fd);
            last_hb_ns = now_ns;
        }

        if (prc < 0) {
            if (errno == EINTR) {
                continue;
            }
            perror("poll serial");
            break;
        }
        if (prc == 0 || !(pfd.revents & POLLIN)) {
            continue;
        }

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
            if (c == '\a') {
                /* CANable firmware error indicator (BELL, no CR): drop it so it
                 * cannot corrupt the head of the next valid t... frame. */
                continue;
            }
            if (c == '\r' || c == '\n') {
                if (line_pos > 0) {
                    line[line_pos] = '\0';
                    can_frame_msg_t frame;
                    if (slcan_parse_line(line, &frame, now_monotonic_ns()) == 0) {
                        guard_reply_t reply;
                        memset(&reply, 0, sizeof(reply));
                        if (MsgSend(guard_fd, &frame, sizeof(frame),
                                    &reply, sizeof(reply)) == -1) {
                            perror("MsgSend(MSG_CAN_FRAME)");
                            close(guard_fd);
                            guard_fd = connect_guard();
                            if (guard_fd < 0) {
                                g_running = 0;
                                break;
                            }
                        } else if (reply.has_tx_frame) {
                            transmit_slcan_reply(ser_fd, &reply);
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
    if (hb_fd >= 0) {
        close(hb_fd);
    }
    return EXIT_SUCCESS;
}
