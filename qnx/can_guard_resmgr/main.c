#include <errno.h>
#include <math.h>
#include <signal.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <sys/dispatch.h>
#include <sys/iofunc.h>
#include <sys/neutrino.h>
#include <sys/resmgr.h>

#include "../common/can_ipc.h"

#define FLOOD_WINDOW_NS      1000000000ULL /* 1 second */
#define FLOOD_LIMIT_PER_SEC  50u
#define FLOOD_RING_SIZE      128u
#define SPEED_JUMP_MAX_X10   250u          /* 25.0 km/h in 0.1 km/h units */
#define SPEED_MAX_VALID_X10  2200u         /* 220.0 km/h */
#define RPM_MAX_VALID        8000u
#define ALERT_HOLD_NS        5000000000ULL /* Auto-clear banner after 5s quiet */
#define EVENT_LOG_COUNT      6
#define SNAPSHOT_BUF_SIZE    4096

typedef struct {
    /* Vehicle state */
    uint16_t speed_x10;
    int      has_speed;
    uint64_t last_speed_ns;
    uint8_t  gear;
    uint16_t rpm;
    uint8_t  brake;
    uint8_t  door_unlocked; /* 0 = LOCKED, 1 = UNLOCKED */

    /* Security & counters */
    uint32_t total_frames;
    uint32_t valid_frames;
    uint32_t alert_unknown_id;
    uint32_t alert_unsafe_unlock;
    uint32_t alert_speed_spoof;
    uint32_t alert_flood_dos;
    uint32_t last_alert;
    uint64_t last_alert_ns;
    uint32_t msg_rate_1s;

    /* Flood sliding window ring buffer */
    uint64_t ts_ring[FLOOD_RING_SIZE];
    uint32_t ts_head;
    uint32_t ts_count;

    /* Self-healing telemetry from ha_supervisor */
    uint32_t drv_restart_count;
    uint32_t drv_pid;
    double   last_recovery_ms;

    /* Recent event ring */
    char     events[EVENT_LOG_COUNT][128];
    int      event_head;
    int      event_count;

    uint64_t start_ns;
} guard_state_t;

static guard_state_t g_state;
static volatile sig_atomic_t g_running = 1;

static uint64_t now_monotonic_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

static const char *gear_to_str(uint8_t g) {
    switch (g) {
        case GEAR_P: return "P";
        case GEAR_R: return "R";
        case GEAR_N: return "N";
        case GEAR_D: return "D";
        default:     return "?";
    }
}

static const char *alert_to_str(uint32_t a) {
    switch (a) {
        case ALERT_NONE:               return "NORMAL";
        case ALERT_UNKNOWN_ID:         return "UNKNOWN_ID";
        case ALERT_UNSAFE_DOOR_UNLOCK: return "SAFE_LOCK";
        case ALERT_SPEED_SPOOF:        return "SPOOF_ALERT";
        case ALERT_FLOOD_DOS:          return "FLOOD_ALERT";
        default:                       return "ALERT";
    }
}

static void push_event(const char *msg) {
    double uptime_s = (double)(now_monotonic_ns() - g_state.start_ns) / 1e9;
    snprintf(g_state.events[g_state.event_head],
             sizeof(g_state.events[0]),
             "[%7.2fs] %s", uptime_s, msg);
    g_state.event_head = (g_state.event_head + 1) % EVENT_LOG_COUNT;
    if (g_state.event_count < EVENT_LOG_COUNT) {
        g_state.event_count++;
    }
}

static uint32_t update_flood_window(uint64_t now_ns) {
    g_state.ts_ring[g_state.ts_head] = now_ns;
    g_state.ts_head = (g_state.ts_head + 1u) % FLOOD_RING_SIZE;
    if (g_state.ts_count < FLOOD_RING_SIZE) {
        g_state.ts_count++;
    }

    uint32_t in_window = 0;
    for (uint32_t i = 0; i < g_state.ts_count; i++) {
        uint64_t t = g_state.ts_ring[i];
        if (now_ns >= t && (now_ns - t) <= FLOOD_WINDOW_NS) {
            in_window++;
        }
    }
    g_state.msg_rate_1s = in_window;
    return in_window;
}

static int32_t process_can_frame(const can_frame_msg_t *f) {
    uint64_t now_ns = (f->rx_ns != 0) ? f->rx_ns : now_monotonic_ns();
    char logbuf[112];

    g_state.total_frames++;

    /* Rule 4: CAN Bus Flood / DoS check */
    uint32_t rate = update_flood_window(now_ns);
    if (rate > FLOOD_LIMIT_PER_SEC) {
        g_state.alert_flood_dos++;
        g_state.last_alert    = ALERT_FLOOD_DOS;
        g_state.last_alert_ns = now_ns;
        if (g_state.alert_flood_dos == 1 || (g_state.alert_flood_dos % 20) == 0) {
            snprintf(logbuf, sizeof(logbuf),
                     "FLOOD_ALERT: %u msg/s (> %u) ID=0x%03X",
                     rate, FLOOD_LIMIT_PER_SEC, f->can_id);
            push_event(logbuf);
        }
        return ALERT_FLOOD_DOS;
    }

    /* Rule 1: Whitelist check */
    if (f->can_id != CAN_ID_SPEED_GEAR &&
        f->can_id != CAN_ID_RPM_BRAKE &&
        f->can_id != CAN_ID_DOOR_CMD) {
        g_state.alert_unknown_id++;
        g_state.last_alert    = ALERT_UNKNOWN_ID;
        g_state.last_alert_ns = now_ns;
        snprintf(logbuf, sizeof(logbuf),
                 "BLOCKED UNKNOWN_ID: 0x%03X (dlc=%u)", f->can_id, f->dlc);
        push_event(logbuf);
        return ALERT_UNKNOWN_ID;
    }

    if (f->can_id == CAN_ID_SPEED_GEAR && f->dlc >= 3) {
        uint16_t spd_x10 = (uint16_t)(((uint16_t)f->data[0] << 8) | f->data[1]);
        uint8_t  gear    = f->data[2];

        /* Rule 3: Plausibility / Speed spoofing check */
        if (spd_x10 > SPEED_MAX_VALID_X10) {
            g_state.alert_speed_spoof++;
            g_state.last_alert    = ALERT_SPEED_SPOOF;
            g_state.last_alert_ns = now_ns;
            snprintf(logbuf, sizeof(logbuf),
                     "BLOCKED SPOOF: speed %.1f km/h out of range", spd_x10 / 10.0);
            push_event(logbuf);
            return ALERT_SPEED_SPOOF;
        }
        if (g_state.has_speed &&
            now_ns >= g_state.last_speed_ns &&
            (now_ns - g_state.last_speed_ns) < 2000000000ULL) {
            uint16_t diff = (spd_x10 > g_state.speed_x10)
                                ? (uint16_t)(spd_x10 - g_state.speed_x10)
                                : (uint16_t)(g_state.speed_x10 - spd_x10);
            if (diff > SPEED_JUMP_MAX_X10) {
                g_state.alert_speed_spoof++;
                g_state.last_alert    = ALERT_SPEED_SPOOF;
                g_state.last_alert_ns = now_ns;
                snprintf(logbuf, sizeof(logbuf),
                         "BLOCKED SPOOF: jump %.1f -> %.1f km/h",
                         g_state.speed_x10 / 10.0, spd_x10 / 10.0);
                push_event(logbuf);
                return ALERT_SPEED_SPOOF;
            }
        }

        g_state.speed_x10     = spd_x10;
        g_state.gear          = gear;
        g_state.has_speed     = 1;
        g_state.last_speed_ns = now_ns;
        g_state.valid_frames++;
        return ALERT_NONE;
    }

    if (f->can_id == CAN_ID_RPM_BRAKE && f->dlc >= 3) {
        uint16_t rpm = (uint16_t)(((uint16_t)f->data[0] << 8) | f->data[1]);
        if (rpm <= RPM_MAX_VALID) {
            g_state.rpm   = rpm;
            g_state.brake = f->data[2] ? 1u : 0u;
            g_state.valid_frames++;
        }
        return ALERT_NONE;
    }

    if (f->can_id == CAN_ID_DOOR_CMD && f->dlc >= 1) {
        uint8_t unlock_req = f->data[0] ? 1u : 0u;
        if (unlock_req) {
            /* Rule 2: Unsafe door unlock while moving or not in Park */
            if (g_state.gear != GEAR_P || g_state.speed_x10 >= 50u) {
                g_state.door_unlocked = 0u;
                g_state.alert_unsafe_unlock++;
                g_state.last_alert    = ALERT_UNSAFE_DOOR_UNLOCK;
                g_state.last_alert_ns = now_ns;
                snprintf(logbuf, sizeof(logbuf),
                         "BLOCKED UNSAFE UNLOCK: Gear=%s Speed=%.1f km/h -> SAFE_LOCK",
                         gear_to_str(g_state.gear), g_state.speed_x10 / 10.0);
                push_event(logbuf);
                return ALERT_UNSAFE_DOOR_UNLOCK;
            }
            g_state.door_unlocked = 1u;
            g_state.valid_frames++;
            push_event("DOOR UNLOCKED (Park & Speed < 5 km/h)");
            return ALERT_NONE;
        } else {
            g_state.door_unlocked = 0u;
            g_state.valid_frames++;
            push_event("DOOR LOCKED");
            return ALERT_NONE;
        }
    }

    g_state.valid_frames++;
    return ALERT_NONE;
}

static size_t format_status_snapshot(char *buf, size_t cap) {
    uint32_t total_alerts = g_state.alert_unknown_id +
                            g_state.alert_unsafe_unlock +
                            g_state.alert_speed_spoof +
                            g_state.alert_flood_dos;
    uint64_t now_ns = now_monotonic_ns();
    double uptime_s = (double)(now_ns - g_state.start_ns) / 1e9;
    uint32_t display_status = g_state.last_alert;
    if (display_status != ALERT_NONE &&
        now_ns >= g_state.last_alert_ns &&
        (now_ns - g_state.last_alert_ns) >= ALERT_HOLD_NS) {
        display_status = ALERT_NONE;
    }

    int n = snprintf(
        buf, cap,
        "STATUS=%s\n"
        "UPTIME_S=%.1f\n"
        "SPEED_KMH=%.1f\n"
        "GEAR=%s\n"
        "RPM=%u\n"
        "BRAKE=%s\n"
        "DOOR=%s\n"
        "TOTAL_FRAMES=%u\n"
        "VALID_FRAMES=%u\n"
        "MSG_RATE_1S=%u\n"
        "ALERTS_TOTAL=%u\n"
        "ALERT_UNKNOWN_ID=%u\n"
        "ALERT_UNSAFE_UNLOCK=%u\n"
        "ALERT_SPEED_SPOOF=%u\n"
        "ALERT_FLOOD_DOS=%u\n"
        "DRV_RESTARTS=%u\n"
        "DRV_PID=%u\n"
        "LAST_RECOVERY_MS=%.2f\n"
        "EVENTS_BEGIN\n",
        alert_to_str(display_status),
        uptime_s,
        g_state.speed_x10 / 10.0,
        gear_to_str(g_state.gear),
        g_state.rpm,
        g_state.brake ? "PRESSED" : "RELEASED",
        g_state.door_unlocked ? "UNLOCKED" : "LOCKED",
        g_state.total_frames,
        g_state.valid_frames,
        g_state.msg_rate_1s,
        total_alerts,
        g_state.alert_unknown_id,
        g_state.alert_unsafe_unlock,
        g_state.alert_speed_spoof,
        g_state.alert_flood_dos,
        g_state.drv_restart_count,
        g_state.drv_pid,
        g_state.last_recovery_ms);

    if (n < 0 || (size_t)n >= cap) {
        return cap > 0 ? cap - 1 : 0;
    }

    size_t pos = (size_t)n;
    int start_idx = (g_state.event_count < EVENT_LOG_COUNT) ? 0 : g_state.event_head;
    for (int i = 0; i < g_state.event_count; i++) {
        int idx = (start_idx + i) % EVENT_LOG_COUNT;
        int w = snprintf(buf + pos, cap - pos, "%s\n", g_state.events[idx]);
        if (w < 0 || pos + (size_t)w >= cap) {
            break;
        }
        pos += (size_t)w;
    }
    int end_w = snprintf(buf + pos, cap - pos, "EVENTS_END\n");
    if (end_w > 0 && pos + (size_t)end_w < cap) {
        pos += (size_t)end_w;
    }
    return pos;
}

static int io_read(resmgr_context_t *ctp, io_read_t *msg, RESMGR_OCB_T *ocb_ptr) {
    iofunc_ocb_t *ocb = (iofunc_ocb_t *)ocb_ptr;
    int nonblock = 0;
    int status = iofunc_read_verify(ctp, msg, ocb, &nonblock);
    if (status != EOK) {
        return status;
    }

    if ((msg->i.xtype & _IO_XTYPE_MASK) != _IO_XTYPE_NONE) {
        return ENOSYS;
    }

    static char snap[SNAPSHOT_BUF_SIZE];
    size_t total_len = format_status_snapshot(snap, sizeof(snap));

    if ((size_t)ocb->offset >= total_len) {
        _IO_SET_READ_NBYTES(ctp, 0);
        return _RESMGR_NPARTS(0);
    }

    size_t avail = total_len - (size_t)ocb->offset;
    size_t nbytes = msg->i.nbytes < avail ? msg->i.nbytes : avail;

    ocb->offset += (off_t)nbytes;
    MsgReply(ctp->rcvid, (int64_t)nbytes, snap + (ocb->offset - (off_t)nbytes), nbytes);
    return _RESMGR_NOREPLY;
}

static int handle_ipc_msg(message_context_t *ctp, int code, unsigned flags, void *handle) {
    (void)code;
    (void)flags;
    (void)handle;

    uint16_t msg_type = *(const uint16_t *)ctp->msg;
    guard_reply_t reply;
    memset(&reply, 0, sizeof(reply));

    if (msg_type == MSG_CAN_FRAME) {
        const can_frame_msg_t *f = (const can_frame_msg_t *)ctp->msg;
        reply.status = process_can_frame(f);
    } else if (msg_type == MSG_RECOVERY_REPORT) {
        const recovery_report_msg_t *r = (const recovery_report_msg_t *)ctp->msg;
        g_state.drv_restart_count = r->restart_count;
        g_state.drv_pid           = r->child_pid;
        char logbuf[112];
        if (r->restart_count == 0) {
            snprintf(logbuf, sizeof(logbuf),
                     "ha_supervisor online: monitoring can_rx_drv (pid=%u)",
                     r->child_pid);
        } else {
            g_state.last_recovery_ms = r->recovery_ms;
            snprintf(logbuf, sizeof(logbuf),
                     "SELF-HEALING: can_rx_drv respawned (#%u, pid=%u) in %.2f ms",
                     r->restart_count, r->child_pid, r->recovery_ms);
        }
        push_event(logbuf);
        reply.status = 0;
    } else {
        MsgError(ctp->rcvid, ENOSYS);
        return 0;
    }

    reply.total_frames = g_state.total_frames;
    reply.alert_count  = g_state.alert_unknown_id + g_state.alert_unsafe_unlock +
                         g_state.alert_speed_spoof + g_state.alert_flood_dos;

    MsgReply(ctp->rcvid, EOK, &reply, sizeof(reply));
    return 0;
}

static void on_signal(int sig) {
    (void)sig;
    g_running = 0;
}

int main(void) {
    memset(&g_state, 0, sizeof(g_state));
    g_state.start_ns = now_monotonic_ns();
    push_event("can_guard_resmgr started (/dev/can_guard ready)");

    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);

    dispatch_t *dpp = dispatch_create();
    if (!dpp) {
        perror("dispatch_create");
        return EXIT_FAILURE;
    }

    resmgr_attr_t resmgr_attr;
    memset(&resmgr_attr, 0, sizeof(resmgr_attr));
    resmgr_attr.nparts_max   = 1;
    resmgr_attr.msg_max_size = 2048;

    static resmgr_connect_funcs_t connect_funcs;
    static resmgr_io_funcs_t      io_funcs;
    static iofunc_attr_t          attr;

    iofunc_func_init(_RESMGR_CONNECT_NFUNCS, &connect_funcs,
                     _RESMGR_IO_NFUNCS, &io_funcs);
    io_funcs.read = io_read;

    iofunc_attr_init(&attr, S_IFCHR | 0666, NULL, NULL);

    int id = resmgr_attach(dpp, &resmgr_attr, GUARD_DEV_PATH,
                           _FTYPE_ANY, 0, &connect_funcs, &io_funcs, &attr);
    if (id == -1) {
        perror("resmgr_attach");
        return EXIT_FAILURE;
    }

    if (message_attach(dpp, NULL, MSG_CAN_FRAME, MSG_RECOVERY_REPORT,
                       handle_ipc_msg, NULL) == -1) {
        perror("message_attach");
        return EXIT_FAILURE;
    }

    dispatch_context_t *ctp = dispatch_context_alloc(dpp);
    if (!ctp) {
        perror("dispatch_context_alloc");
        return EXIT_FAILURE;
    }

    printf("[can_guard_resmgr] mounted %s (pid=%d)\n", GUARD_DEV_PATH, (int)getpid());
    fflush(stdout);

    while (g_running) {
        if ((ctp = dispatch_block(ctp)) == NULL) {
            if (errno == EINTR) {
                continue;
            }
            perror("dispatch_block");
            break;
        }
        dispatch_handler(ctp);
    }

    resmgr_detach(dpp, id, _RESMGR_DETACH_ALL);
    return EXIT_SUCCESS;
}
