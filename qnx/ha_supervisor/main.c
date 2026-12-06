#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <sched.h>
#include <signal.h>
#include <spawn.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/neutrino.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "../common/can_ipc.h"

#define HB_TIMEOUT_NS        600000000ULL   /* 600 ms hang detection threshold */
#define HB_STARTUP_GRACE_NS 1000000000ULL   /* 1.0 s startup grace for SLCAN init */
#define BACKOFF_RESET_NS    1000000000ULL   /* Crash-loop if child dies within 1.0 s */
#define BACKOFF_BASE_MS     50u
#define BACKOFF_MAX_MS      2000u

extern char **environ;

static volatile sig_atomic_t g_running = 1;
static pid_t g_child_pid = -1;
static int   g_sig_pipe[2] = { -1, -1 };

static void on_term_signal(int sig) {
    (void)sig;
    g_running = 0;
    if (g_child_pid > 0) {
        kill(g_child_pid, SIGTERM);
    }
}

static void on_sigchld(int sig) {
    (void)sig;
    if (g_sig_pipe[1] >= 0) {
        const char b = 'C';
        ssize_t w = write(g_sig_pipe[1], &b, 1);
        (void)w;
    }
}

static uint64_t now_monotonic_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

static void sleep_ms(uint32_t ms) {
    struct timespec req;
    req.tv_sec  = (time_t)(ms / 1000u);
    req.tv_nsec = (long)(ms % 1000u) * 1000000L;
    while (nanosleep(&req, &req) == -1 && errno == EINTR && g_running) {
        /* resume remaining sleep unless terminating */
    }
}

static uint32_t compute_backoff_ms(uint64_t fault_ns, uint64_t last_spawn_ns,
                                   uint32_t *fast_faults) {
    if (last_spawn_ns != 0 && fault_ns >= last_spawn_ns &&
        (fault_ns - last_spawn_ns) < BACKOFF_RESET_NS) {
        (*fast_faults)++;
    } else {
        *fast_faults = 0u;
        return 0u; /* Child ran >= 1.0 s; respawn immediately for ms-level HA */
    }

    uint32_t shift = *fast_faults - 1u;
    if (shift > 6u) {
        shift = 6u;
    }
    uint32_t delay = BACKOFF_BASE_MS << shift;
    return (delay > BACKOFF_MAX_MS) ? BACKOFF_MAX_MS : delay;
}

static void set_nonblock(int fd) {
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags >= 0) {
        fcntl(fd, F_SETFL, flags | O_NONBLOCK);
    }
}

static void boost_priority(void) {
    struct sched_param sp;
    int policy = 0;
    if (sched_getparam(0, &sp) == 0) {
        policy = sched_getscheduler(0);
        sp.sched_priority += 2;
        if (sched_setscheduler(0, policy, &sp) == 0) {
            printf("[ha_supervisor] priority boosted to %d\n", sp.sched_priority);
        }
    }
}

static void report_to_guard(uint32_t restart_count, pid_t child_pid,
                            uint16_t fault_type, uint64_t fault_ns,
                            double detect_ms, double spawn_ms) {
    int fd = open(GUARD_DEV_PATH, O_RDWR);
    if (fd < 0) {
        return;
    }

    recovery_report_msg_t msg;
    memset(&msg, 0, sizeof(msg));
    msg.type          = MSG_RECOVERY_REPORT;
    msg.fault_type    = fault_type;
    msg.restart_count = restart_count;
    msg.child_pid     = (uint32_t)child_pid;
    msg.fault_ns      = fault_ns;
    msg.detect_ms     = detect_ms;
    msg.spawn_ms      = spawn_ms;

    guard_reply_t reply;
    MsgSend(fd, &msg, sizeof(msg), &reply, sizeof(reply));
    close(fd);
}

static pid_t spawn_driver(const char *drv_path, const char *serial_dev, int *out_hb_read_fd) {
    int hb_pipe[2] = { -1, -1 };
    if (pipe(hb_pipe) != 0) {
        perror("pipe(hb)");
        return -1;
    }

    set_nonblock(hb_pipe[0]);
    set_nonblock(hb_pipe[1]);

    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_addclose(&actions, hb_pipe[0]);
    if (g_sig_pipe[0] >= 0) posix_spawn_file_actions_addclose(&actions, g_sig_pipe[0]);
    if (g_sig_pipe[1] >= 0) posix_spawn_file_actions_addclose(&actions, g_sig_pipe[1]);

    char hb_fd_str[16];
    snprintf(hb_fd_str, sizeof(hb_fd_str), "%d", hb_pipe[1]);

    char *argv[4];
    argv[0] = (char *)drv_path;
    argv[1] = (char *)serial_dev;
    argv[2] = hb_fd_str;
    argv[3] = NULL;

    pid_t pid = -1;
    int rc = posix_spawn(&pid, drv_path, &actions, NULL, argv, environ);
    posix_spawn_file_actions_destroy(&actions);

    /* Parent closes write end */
    close(hb_pipe[1]);

    if (rc != 0) {
        close(hb_pipe[0]);
        fprintf(stderr, "[ha_supervisor] posix_spawn(%s) failed: %s\n",
                drv_path, strerror(rc));
        return -1;
    }

    *out_hb_read_fd = hb_pipe[0];
    return pid;
}

static void drain_fd(int fd) {
    char tmp[64];
    while (read(fd, tmp, sizeof(tmp)) > 0) {
        /* drain */
    }
}

int main(int argc, char **argv) {
    const char *drv_path   = (argc > 1) ? argv[1] : "./can_rx_drv";
    const char *serial_dev = (argc > 2) ? argv[2] : "/dev/serusb1";

    if (pipe(g_sig_pipe) != 0) {
        perror("pipe(sig)");
        return EXIT_FAILURE;
    }
    set_nonblock(g_sig_pipe[0]);
    set_nonblock(g_sig_pipe[1]);

    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = on_sigchld;
    sa.sa_flags   = SA_NOCLDSTOP;
#ifdef SA_RESTART
    sa.sa_flags  |= SA_RESTART;
#endif
    sigaction(SIGCHLD, &sa, NULL);

    signal(SIGINT, on_term_signal);
    signal(SIGTERM, on_term_signal);

    boost_priority();

    uint32_t restart_count = 0;
    uint32_t fast_faults   = 0;
    uint64_t last_spawn_ns = 0;
    int hb_read_fd = -1;

    printf("[ha_supervisor] v2.0 supervising %s (%s, hang_timeout=600ms)\n",
           drv_path, serial_dev);
    fflush(stdout);

    g_child_pid = spawn_driver(drv_path, serial_dev, &hb_read_fd);
    if (g_child_pid < 0) {
        return EXIT_FAILURE;
    }
    uint64_t last_hb_ns   = now_monotonic_ns();
    last_spawn_ns         = last_hb_ns;
    int      received_hb  = 0;

    printf("[ha_supervisor] initial driver pid=%d\n", (int)g_child_pid);
    fflush(stdout);
    report_to_guard(0, g_child_pid, FAULT_NONE, 0, 0.0, 0.0);

    while (g_running) {
        struct pollfd pfds[2];
        pfds[0].fd      = g_sig_pipe[0];
        pfds[0].events  = POLLIN;
        pfds[0].revents = 0;
        pfds[1].fd      = hb_read_fd;
        pfds[1].events  = POLLIN;
        pfds[1].revents = 0;

        int prc = poll(pfds, 2, 50);
        if (prc < 0 && errno != EINTR) {
            perror("poll");
            break;
        }
        if (!g_running) {
            break;
        }

        if (pfds[0].revents & POLLIN) {
            drain_fd(g_sig_pipe[0]);
        }

        if (pfds[1].revents & POLLIN) {
            char hb_buf[64];
            ssize_t n = read(hb_read_fd, hb_buf, sizeof(hb_buf));
            if (n > 0) {
                last_hb_ns  = now_monotonic_ns();
                received_hb = 1;
            }
        }

        /* 1. Check Crash (non-blocking waitpid) */
        int status = 0;
        pid_t dead = waitpid(g_child_pid, &status, WNOHANG);
        if (dead == g_child_pid) {
            uint64_t t_fault = now_monotonic_ns();
            restart_count++;

            if (hb_read_fd >= 0) {
                close(hb_read_fd);
                hb_read_fd = -1;
            }

            if (WIFSIGNALED(status)) {
                printf("[ha_supervisor] CRASH: driver pid=%d killed by sig %d -> respawning...\n",
                       (int)dead, WTERMSIG(status));
            } else {
                printf("[ha_supervisor] CRASH: driver pid=%d exited (%d) -> respawning...\n",
                       (int)dead, WEXITSTATUS(status));
            }
            fflush(stdout);

            uint32_t backoff_ms = compute_backoff_ms(t_fault, last_spawn_ns, &fast_faults);
            if (backoff_ms > 0u) {
                printf("[ha_supervisor] fault-loop backoff: sleeping %u ms (streak=%u)\n",
                       backoff_ms, fast_faults);
                fflush(stdout);
                sleep_ms(backoff_ms);
                if (!g_running) {
                    break;
                }
            }

            uint64_t t_spawn_start = now_monotonic_ns();
            pid_t new_pid = spawn_driver(drv_path, serial_dev, &hb_read_fd);
            uint64_t t_spawn = now_monotonic_ns();
            if (new_pid < 0) {
                sleep_ms(100u);
                continue;
            }

            g_child_pid   = new_pid;
            last_hb_ns    = t_spawn;
            last_spawn_ns = t_spawn;
            received_hb   = 0;
            double spawn_ms = (double)(t_spawn - t_spawn_start) / 1e6;

            printf("[ha_supervisor] RECOVERED(CRASH): #%u new pid=%d spawn=%.2f ms\n",
                   restart_count, (int)new_pid, spawn_ms);
            fflush(stdout);

            report_to_guard(restart_count, new_pid, FAULT_CRASH, t_fault, 0.0, spawn_ms);
            continue;
        }

        /* 2. Check Hang (heartbeat timeout > 600 ms) */
        uint64_t now_ns   = now_monotonic_ns();
        uint64_t limit_ns = received_hb ? HB_TIMEOUT_NS : HB_STARTUP_GRACE_NS;
        if (now_ns >= last_hb_ns && (now_ns - last_hb_ns) > limit_ns) {
            uint64_t t_fault  = now_ns;
            double   detect_ms = (double)(now_ns - last_hb_ns) / 1e6;
            restart_count++;

            printf("[ha_supervisor] HANG: driver pid=%d silent for %.1f ms -> SIGKILL & respawn...\n",
                   (int)g_child_pid, detect_ms);
            fflush(stdout);

            kill(g_child_pid, SIGKILL);
            waitpid(g_child_pid, NULL, 0);
            drain_fd(g_sig_pipe[0]);

            if (hb_read_fd >= 0) {
                close(hb_read_fd);
                hb_read_fd = -1;
            }

            uint32_t backoff_ms = compute_backoff_ms(t_fault, last_spawn_ns, &fast_faults);
            if (backoff_ms > 0u) {
                printf("[ha_supervisor] fault-loop backoff: sleeping %u ms (streak=%u)\n",
                       backoff_ms, fast_faults);
                fflush(stdout);
                sleep_ms(backoff_ms);
                if (!g_running) {
                    break;
                }
            }

            uint64_t t_spawn_start = now_monotonic_ns();
            pid_t new_pid = spawn_driver(drv_path, serial_dev, &hb_read_fd);
            uint64_t t_spawn = now_monotonic_ns();
            if (new_pid < 0) {
                sleep_ms(100u);
                continue;
            }

            g_child_pid   = new_pid;
            last_hb_ns    = t_spawn;
            last_spawn_ns = t_spawn;
            received_hb   = 0;
            double spawn_ms = (double)(t_spawn - t_spawn_start) / 1e6;

            printf("[ha_supervisor] RECOVERED(HANG): #%u new pid=%d detect=%.1fms spawn=%.2fms\n",
                   restart_count, (int)new_pid, detect_ms, spawn_ms);
            fflush(stdout);

            report_to_guard(restart_count, new_pid, FAULT_HANG, t_fault, detect_ms, spawn_ms);
        }
    }

    if (g_child_pid > 0) {
        kill(g_child_pid, SIGTERM);
        waitpid(g_child_pid, NULL, 0);
    }
    if (hb_read_fd >= 0) close(hb_read_fd);
    if (g_sig_pipe[0] >= 0) close(g_sig_pipe[0]);
    if (g_sig_pipe[1] >= 0) close(g_sig_pipe[1]);
    return EXIT_SUCCESS;
}
