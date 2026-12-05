#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "../common/can_ipc.h"

#define C_RESET  "\033[0m"
#define C_BOLD   "\033[1m"
#define C_DIM    "\033[2m"
#define C_RED    "\033[1;31m"
#define C_GREEN  "\033[1;32m"
#define C_YELLOW "\033[1;33m"
#define C_CYAN   "\033[1;36m"

static volatile sig_atomic_t g_running = 1;

static void on_signal(int sig) {
    (void)sig;
    g_running = 0;
}

static void sleep_ms(long ms) {
    struct timespec ts;
    ts.tv_sec = ms / 1000;
    ts.tv_nsec = (ms % 1000) * 1000000L;
    nanosleep(&ts, NULL);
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

static const char *event_line_color(const char *line) {
    if (strstr(line, "SELF-HEAL") != NULL || strstr(line, "WELCOME") != NULL) return C_CYAN;
    if (strstr(line, "FLOOD") != NULL || strstr(line, "BLOCKED") != NULL) return C_RED;
    if (strstr(line, "DENY") != NULL) return C_YELLOW;
    if (strstr(line, "ALLOW") != NULL) return C_GREEN;
    return C_RESET;
}

static void render_events(const char *buf) {
    const char *ev = strstr(buf, "EVENTS_BEGIN\n");
    if (!ev) return;
    ev += strlen("EVENTS_BEGIN\n");
    const char *end = strstr(ev, "EVENTS_END");
    if (!end) return;

    const char *p = ev;
    while (p < end) {
        const char *nl = memchr(p, '\n', (size_t)(end - p));
        size_t len = nl ? (size_t)(nl - p) : (size_t)(end - p);
        if (len > 0) {
            char line[160];
            if (len >= sizeof(line)) len = sizeof(line) - 1;
            memcpy(line, p, len);
            line[len] = '\0';
            printf(" %s%s" C_RESET "\n", event_line_color(line), line);
        }
        if (!nl) break;
        p = nl + 1;
    }
}

static void render_dashboard(const char *buf, int clear_screen) {
    char status[32], uptime[32], telem[16], speed[32], gear[16], rpm[32], brake[16], door[16];
    char uwb_range[48], uwb_auth[48], last_arb[64], arb_allow[16], arb_deny[16];
    char total[32], valid[32], rate[32], alerts[32];
    char a_unk[16], a_door[16], a_spoof[16], a_flood[16], a_pol[16];
    char restarts[16], crashes[16], hangs[16], drv_pid[16], fault[16];
    char det_ms[16], spw_ms[16], rdy_ms[16], e2e_ms[16];

    find_val(buf, "STATUS", status, sizeof(status));
    find_val(buf, "UPTIME_S", uptime, sizeof(uptime));
    find_val(buf, "TELEMETRY", telem, sizeof(telem));
    find_val(buf, "SPEED_KMH", speed, sizeof(speed));
    find_val(buf, "GEAR", gear, sizeof(gear));
    find_val(buf, "RPM", rpm, sizeof(rpm));
    find_val(buf, "BRAKE", brake, sizeof(brake));
    find_val(buf, "DOOR", door, sizeof(door));
    find_val(buf, "UWB_RANGE", uwb_range, sizeof(uwb_range));
    find_val(buf, "UWB_AUTH", uwb_auth, sizeof(uwb_auth));
    find_val(buf, "LAST_ARB", last_arb, sizeof(last_arb));
    find_val(buf, "ARB_ALLOW", arb_allow, sizeof(arb_allow));
    find_val(buf, "ARB_DENY", arb_deny, sizeof(arb_deny));
    find_val(buf, "TOTAL_FRAMES", total, sizeof(total));
    find_val(buf, "VALID_FRAMES", valid, sizeof(valid));
    find_val(buf, "MSG_RATE_1S", rate, sizeof(rate));
    find_val(buf, "ALERTS_TOTAL", alerts, sizeof(alerts));
    find_val(buf, "ALERT_UNKNOWN_ID", a_unk, sizeof(a_unk));
    find_val(buf, "ALERT_UNSAFE_UNLOCK", a_door, sizeof(a_door));
    find_val(buf, "ALERT_SPEED_SPOOF", a_spoof, sizeof(a_spoof));
    find_val(buf, "ALERT_FLOOD_DOS", a_flood, sizeof(a_flood));
    find_val(buf, "ALERT_POLICY_DENY", a_pol, sizeof(a_pol));
    find_val(buf, "DRV_RESTARTS", restarts, sizeof(restarts));
    find_val(buf, "DRV_CRASHES", crashes, sizeof(crashes));
    find_val(buf, "DRV_HANGS", hangs, sizeof(hangs));
    find_val(buf, "DRV_PID", drv_pid, sizeof(drv_pid));
    find_val(buf, "LAST_FAULT", fault, sizeof(fault));
    find_val(buf, "LAST_DETECT_MS", det_ms, sizeof(det_ms));
    find_val(buf, "LAST_SPAWN_MS", spw_ms, sizeof(spw_ms));
    find_val(buf, "LAST_READY_MS", rdy_ms, sizeof(rdy_ms));
    find_val(buf, "LAST_E2E_RX_MS", e2e_ms, sizeof(e2e_ms));

    const char *st_color    = (strcmp(status, "NORMAL") == 0) ? C_GREEN : C_RED;
    const char *tm_color    = (strcmp(telem, "FRESH") == 0) ? C_GREEN : C_YELLOW;
    const char *door_color  = (strcmp(door, "UNLOCKED") == 0) ? C_CYAN : C_GREEN;
    const char *rng_color   = (strstr(uwb_range, "DRIVER") != NULL || strstr(uwb_range, "TRUNK") != NULL)
                                  ? C_GREEN
                              : (strstr(uwb_range, "WELCOME") != NULL) ? C_CYAN
                              : (strstr(uwb_range, "FAR") != NULL) ? C_YELLOW : C_DIM;
    const char *uwb_color   = (strncmp(uwb_auth, "VALID", 5) == 0) ? C_GREEN : C_DIM;
    const char *arb_color   = (strstr(last_arb, "ALLOW") != NULL) ? C_GREEN
                              : (strstr(last_arb, "DENY") != NULL) ? C_RED : C_DIM;
    const char *fault_color = (strcmp(fault, "NONE") == 0) ? C_GREEN
                              : (strcmp(fault, "HANG") == 0) ? C_YELLOW : C_RED;

    if (clear_screen) {
        printf("\033[H\033[J");
    }
    printf(C_CYAN C_BOLD
           "========================================================================\n"
           "  QNX 8.0 Self-Healing Vehicle CAN Safety Guard v2.0 (/dev/can_guard)\n"
           "========================================================================\n"
           C_RESET);
    printf(" System Status : %s%-14s" C_RESET " | Telemetry: %s%-6s" C_RESET " | Uptime: %ss\n",
           st_color, status, tm_color, telem, uptime);
    printf(" QNX Decision  : %s>>> %-52s <<<" C_RESET "\n", arb_color, last_arb);
    printf("------------------------------------------------------------------------\n");
    printf(C_BOLD " [Vehicle Telemetry & Policy Arbitration]\n" C_RESET);
    printf("   Speed : %6s km/h | Gear : %-3s | RPM : %5s | Brake : %-8s\n",
           speed, gear, rpm, brake);
    printf("   Door  : %s%-10s" C_RESET "  | UWB Range : %s%-26s" C_RESET " | Token: %s%s" C_RESET "\n",
           door_color, door, rng_color, uwb_range, uwb_color, uwb_auth);
    printf("   Arb   : " C_GREEN "ALLOW=%-4s" C_RESET " " C_RED "DENY=%-4s" C_RESET
           " (Synthetic UWB / Policy Prototype)\n",
           arb_allow, arb_deny);
    printf("------------------------------------------------------------------------\n");
    printf(C_BOLD " [Security & CAN Bus Stats]\n" C_RESET);
    printf("   Frames : Total=%-7s Valid=%-7s Rate=%s msg/s\n", total, valid, rate);
    printf("   Alerts : %s%-5s" C_RESET " (Unk:%s Unsafe:%s Spoof:%s Flood:%s Policy:%s)\n",
           (strcmp(alerts, "0") == 0) ? C_GREEN : C_YELLOW,
           alerts, a_unk, a_door, a_spoof, a_flood, a_pol);
    printf("------------------------------------------------------------------------\n");
    printf(C_BOLD " [Microkernel Self-Healing (ha_supervisor: Crash + 600ms Hang)]\n" C_RESET);
    printf("   Restarts : %-3s (Crash:%s Hang:%s) | Active PID : %-8s | Last : %s%s" C_RESET "\n",
           restarts, crashes, hangs, drv_pid, fault_color, fault);
    printf("   Latency  : Detect=%sms | Spawn=%sms | Ready=%sms | E2E_RX=%sms\n",
           det_ms, spw_ms, rdy_ms, e2e_ms);
    printf("------------------------------------------------------------------------\n");
    printf(C_BOLD " [Recent Security & HA Events]\n" C_RESET);
    render_events(buf);
    printf("========================================================================\n");
    printf(" Press Ctrl+C to exit dashboard (resource manager keeps running).\n");
    fflush(stdout);
}

static void run_demo_preview(void) {
    const char *sample =
        "STATUS=NORMAL\n"
        "UPTIME_S=42.3\n"
        "TELEMETRY=FRESH\n"
        "SPEED_KMH=0.0\n"
        "GEAR=P\n"
        "RPM=800\n"
        "BRAKE=PRESSED\n"
        "DOOR=UNLOCKED\n"
        "UWB_RANGE=1.00m (-55dBm) [DRIVER]\n"
        "UWB_AUTH=VALID(2.4s)\n"
        "LAST_ARB=0x400 seq=05 ALLOW(OK)\n"
        "ARB_ALLOW=3\n"
        "ARB_DENY=5\n"
        "TOTAL_FRAMES=846\n"
        "VALID_FRAMES=841\n"
        "MSG_RATE_1S=20\n"
        "ALERTS_TOTAL=5\n"
        "ALERT_UNKNOWN_ID=1\n"
        "ALERT_UNSAFE_UNLOCK=1\n"
        "ALERT_SPEED_SPOOF=1\n"
        "ALERT_FLOOD_DOS=0\n"
        "ALERT_POLICY_DENY=2\n"
        "DRV_RESTARTS=2\n"
        "DRV_CRASHES=1\n"
        "DRV_HANGS=1\n"
        "DRV_PID=532510\n"
        "LAST_FAULT=HANG\n"
        "LAST_DETECT_MS=608.40\n"
        "LAST_SPAWN_MS=1.18\n"
        "LAST_READY_MS=64.20\n"
        "LAST_E2E_RX_MS=105.10\n"
        "EVENTS_BEGIN\n"
        "[  35.10s] UWB DENY(RSSI_MISMATCH): dist=120cm rssi=-95dBm\n"
        "[  37.40s] UWB ALLOW: seq=0x04 dist=120cm rssi=-55dBm (TTL 3.0s)\n"
        "[  38.05s] DOOR UNLOCK ALLOW: seq=0x05 (Park + UWB token consumed)\n"
        "[  39.00s] BLOCKED SPOOF: jump 58.5 -> 210.0 km/h\n"
        "[  40.20s] SELF-HEAL(HANG): respawn #2 pid=532510 detect=608.4ms spawn=1.18ms\n"
        "[  40.31s] SELF-HEAL E2E: spawn=1.18ms ready=64.20ms e2e_rx=105.10ms\n"
        "EVENTS_END\n";
    render_dashboard(sample, 0);
}

int main(int argc, char **argv) {
    if (argc > 1 && strcmp(argv[1], "--demo-preview") == 0) {
        run_demo_preview();
        return EXIT_SUCCESS;
    }

    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);

    char buf[4096];

    while (g_running) {
        int fd = open(GUARD_DEV_PATH, O_RDONLY);
        if (fd < 0) {
            printf("\033[H\033[JWaiting for %s (%s)...\n", GUARD_DEV_PATH, strerror(errno));
            fflush(stdout);
            sleep_ms(500);
            continue;
        }

        ssize_t n = read(fd, buf, sizeof(buf) - 1);
        close(fd);

        if (n > 0) {
            buf[n] = '\0';
            render_dashboard(buf, 1);
        }

        sleep_ms(200); /* 5 Hz refresh */
    }

    return EXIT_SUCCESS;
}
