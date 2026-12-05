#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "../common/can_ipc.h"

#define C_RESET  "\033[0m"
#define C_BOLD   "\033[1m"
#define C_RED    "\033[1;31m"
#define C_GREEN  "\033[1;32m"
#define C_YELLOW "\033[1;33m"
#define C_CYAN   "\033[1;36m"

static volatile sig_atomic_t g_running = 1;

static void on_signal(int sig) {
    (void)sig;
    g_running = 0;
}

static const char *find_val(const char *buf, const char *key, char *out, size_t cap) {
    size_t klen = strlen(key);
    const char *p = buf;
    while ((p = strstr(p, key)) != NULL) {
        if ((p == buf || p[-1] == '\n') && p[klen] == '=') {
            const char *v = p + klen + 1;
            const char *nl = strchr(v, '\n');
            size_t len = nl ? (size_t)(nl - v) : strlen(v);
            if (len >= cap) len = cap - 1;
            memcpy(out, v, len);
            out[len] = '\0';
            return out;
        }
        p += klen;
    }
    snprintf(out, cap, "-");
    return out;
}

static void render_dashboard(const char *buf) {
    char status[32], uptime[32], speed[32], gear[16], rpm[32], brake[16], door[16];
    char total[32], valid[32], rate[32], alerts[32];
    char a_unk[16], a_door[16], a_spoof[16], a_flood[16];
    char restarts[16], drv_pid[16], rec_ms[32];

    find_val(buf, "STATUS", status, sizeof(status));
    find_val(buf, "UPTIME_S", uptime, sizeof(uptime));
    find_val(buf, "SPEED_KMH", speed, sizeof(speed));
    find_val(buf, "GEAR", gear, sizeof(gear));
    find_val(buf, "RPM", rpm, sizeof(rpm));
    find_val(buf, "BRAKE", brake, sizeof(brake));
    find_val(buf, "DOOR", door, sizeof(door));
    find_val(buf, "TOTAL_FRAMES", total, sizeof(total));
    find_val(buf, "VALID_FRAMES", valid, sizeof(valid));
    find_val(buf, "MSG_RATE_1S", rate, sizeof(rate));
    find_val(buf, "ALERTS_TOTAL", alerts, sizeof(alerts));
    find_val(buf, "ALERT_UNKNOWN_ID", a_unk, sizeof(a_unk));
    find_val(buf, "ALERT_UNSAFE_UNLOCK", a_door, sizeof(a_door));
    find_val(buf, "ALERT_SPEED_SPOOF", a_spoof, sizeof(a_spoof));
    find_val(buf, "ALERT_FLOOD_DOS", a_flood, sizeof(a_flood));
    find_val(buf, "DRV_RESTARTS", restarts, sizeof(restarts));
    find_val(buf, "DRV_PID", drv_pid, sizeof(drv_pid));
    find_val(buf, "LAST_RECOVERY_MS", rec_ms, sizeof(rec_ms));

    const char *st_color = (strcmp(status, "NORMAL") == 0) ? C_GREEN : C_RED;

    printf("\033[H\033[J");
    printf(C_CYAN C_BOLD
           "====================================================================\n"
           "   QNX 8.0 Self-Healing Vehicle CAN Safety Guard (/dev/can_guard)\n"
           "====================================================================\n"
           C_RESET);
    printf(" System Status : %s%-14s" C_RESET "   Uptime: %ss\n", st_color, status, uptime);
    printf("--------------------------------------------------------------------\n");
    printf(C_BOLD " [Vehicle Telemetry]\n" C_RESET);
    printf("   Speed : %6s km/h   |  Gear  : %-3s   |  RPM   : %5s\n", speed, gear, rpm);
    printf("   Brake : %-10s    |  Door  : %-10s\n", brake, door);
    printf("--------------------------------------------------------------------\n");
    printf(C_BOLD " [Security & CAN Bus Stats]\n" C_RESET);
    printf("   Total Frames : %-8s | Valid : %-8s | Rate : %s msg/s\n", total, valid, rate);
    printf("   Alerts Total : %s%-8s" C_RESET " (Unknown:%s  UnsafeUnlock:%s  Spoof:%s  Flood:%s)\n",
           (strcmp(alerts, "0") == 0) ? C_GREEN : C_YELLOW,
           alerts, a_unk, a_door, a_spoof, a_flood);
    printf("--------------------------------------------------------------------\n");
    printf(C_BOLD " [Microkernel Self-Healing (ha_supervisor)]\n" C_RESET);
    printf("   Driver Restarts : %-4s | Active PID : %-8s | Last Recovery : %s ms\n",
           restarts, drv_pid, rec_ms);
    printf("--------------------------------------------------------------------\n");
    printf(C_BOLD " [Recent Security & HA Events]\n" C_RESET);

    const char *ev = strstr(buf, "EVENTS_BEGIN\n");
    if (ev) {
        ev += strlen("EVENTS_BEGIN\n");
        const char *end = strstr(ev, "EVENTS_END");
        if (end) {
            fwrite(ev, 1, (size_t)(end - ev), stdout);
        }
    }
    printf("====================================================================\n");
    printf(" Press Ctrl+C to exit dashboard (resource manager keeps running).\n");
    fflush(stdout);
}

int main(void) {
    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);

    char buf[4096];

    while (g_running) {
        int fd = open(GUARD_DEV_PATH, O_RDONLY);
        if (fd < 0) {
            printf("\033[H\033[JWaiting for %s (%s)...\n", GUARD_DEV_PATH, strerror(errno));
            fflush(stdout);
            usleep(500000);
            continue;
        }

        ssize_t n = read(fd, buf, sizeof(buf) - 1);
        close(fd);

        if (n > 0) {
            buf[n] = '\0';
            render_dashboard(buf);
        }

        usleep(200000); /* 5 Hz refresh */
    }

    return EXIT_SUCCESS;
}
