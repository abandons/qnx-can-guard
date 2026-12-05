#include <errno.h>
#include <fcntl.h>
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

extern char **environ;

static volatile sig_atomic_t g_running = 1;
static pid_t g_child_pid = -1;

static void on_signal(int sig) {
    (void)sig;
    g_running = 0;
    if (g_child_pid > 0) {
        kill(g_child_pid, SIGTERM);
    }
}

static uint64_t now_monotonic_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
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

static void report_to_guard(uint32_t restart_count, pid_t child_pid, double recovery_ms) {
    int fd = open(GUARD_DEV_PATH, O_RDWR);
    if (fd < 0) {
        return;
    }

    recovery_report_msg_t msg;
    memset(&msg, 0, sizeof(msg));
    msg.type          = MSG_RECOVERY_REPORT;
    msg.restart_count = restart_count;
    msg.child_pid     = (uint32_t)child_pid;
    msg.recovery_ms   = recovery_ms;

    guard_reply_t reply;
    MsgSend(fd, &msg, sizeof(msg), &reply, sizeof(reply));
    close(fd);
}

static pid_t spawn_driver(const char *drv_path, const char *serial_dev) {
    pid_t pid = -1;
    char *argv[3];
    argv[0] = (char *)drv_path;
    argv[1] = (char *)serial_dev;
    argv[2] = NULL;

    int rc = posix_spawn(&pid, drv_path, NULL, NULL, argv, environ);
    if (rc != 0) {
        fprintf(stderr, "[ha_supervisor] posix_spawn(%s) failed: %s\n",
                drv_path, strerror(rc));
        return -1;
    }
    return pid;
}

int main(int argc, char **argv) {
    const char *drv_path   = (argc > 1) ? argv[1] : "./can_rx_drv";
    const char *serial_dev = (argc > 2) ? argv[2] : "/dev/serusb1";

    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);

    boost_priority();

    uint32_t restart_count = 0;
    printf("[ha_supervisor] supervising %s (%s)\n", drv_path, serial_dev);
    fflush(stdout);

    g_child_pid = spawn_driver(drv_path, serial_dev);
    if (g_child_pid < 0) {
        return EXIT_FAILURE;
    }
    printf("[ha_supervisor] initial driver pid=%d\n", (int)g_child_pid);
    fflush(stdout);
    report_to_guard(0, g_child_pid, 0.0);

    while (g_running) {
        int status = 0;
        pid_t dead = waitpid(g_child_pid, &status, 0);
        if (dead < 0) {
            if (errno == EINTR) {
                continue;
            }
            perror("waitpid");
            break;
        }

        if (!g_running) {
            break;
        }

        uint64_t t_crash = now_monotonic_ns();
        restart_count++;

        if (WIFSIGNALED(status)) {
            printf("[ha_supervisor] ALERT: driver pid=%d killed by signal %d -> respawning...\n",
                   (int)dead, WTERMSIG(status));
        } else {
            printf("[ha_supervisor] ALERT: driver pid=%d exited (%d) -> respawning...\n",
                   (int)dead, WEXITSTATUS(status));
        }
        fflush(stdout);

        pid_t new_pid = spawn_driver(drv_path, serial_dev);
        uint64_t t_respawn = now_monotonic_ns();

        if (new_pid < 0) {
            usleep(100000);
            continue;
        }

        g_child_pid = new_pid;
        double recovery_ms = (double)(t_respawn - t_crash) / 1e6;

        printf("[ha_supervisor] RECOVERED: restart #%u new pid=%d in %.2f ms\n",
               restart_count, (int)new_pid, recovery_ms);
        fflush(stdout);

        report_to_guard(restart_count, new_pid, recovery_ms);
    }

    if (g_child_pid > 0) {
        kill(g_child_pid, SIGTERM);
        waitpid(g_child_pid, NULL, 0);
    }
    return EXIT_SUCCESS;
}
