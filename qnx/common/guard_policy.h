#ifndef GUARD_POLICY_H
#define GUARD_POLICY_H

#include <stddef.h>
#include <stdint.h>

#include "can_ipc.h"

#define RATE_WINDOW_NS          1000000000ULL  /* 1.0 s sliding window */
#define TELEMETRY_STALE_NS      1000000000ULL  /* 1.0 s Fail-Safe timeout */
#define UWB_AUTH_TTL_NS         3000000000ULL  /* 3.0 s one-time UWB token TTL */
#define SPEED_JUMP_WINDOW_NS    2000000000ULL  /* 2.0 s plausibility window */
#define ALERT_HOLD_NS           5000000000ULL  /* 5.0 s auto-clear to NORMAL */

#define RATE_LIMIT_TELEMETRY    25u            /* 0x100 / 0x101 > 25 msg/s */
#define RATE_LIMIT_CMD          10u            /* 0x200 / 0x210 > 10 msg/s */
#define RATE_LIMIT_UNKNOWN      10u            /* Unknown IDs > 10 msg/s */
#define RATE_LIMIT_DENY_TX      2u             /* Max 2 DENY(0x09) TX/s per cmd ID */

#define SPEED_JUMP_MAX_X10      250u           /* 25.0 km/h in 0.1 km/h units */
#define SPEED_ACCEL_MAX_X10_S   430u           /* 43.0 km/h/s (~12 m/s^2) physical limit */
#define SPEED_ACCEL_MARGIN_X10  50u            /* 5.0 km/h measurement margin */
#define SPEED_MAX_VALID_X10     2200u          /* 220.0 km/h */
#define DOOR_UNLOCK_MAX_SPD_X10 50u            /* 5.0 km/h */
#define RPM_MAX_VALID           8000u

#define UWB_WELCOME_DIST_CM     1000u          /* 10.0 m welcome notification threshold */
#define UWB_MAX_DIST_CM         300u           /* 3.0 m prototype threshold */
#define UWB_NEAR_DIST_CM        150u           /* 1.5 m RSSI cross-check range */
#define UWB_MIN_NEAR_RSSI_DBM   (-85)          /* -85 dBm prototype threshold */

#define RATE_RING_SIZE          64u
#define GLOBAL_RATE_RING_SIZE   128u
#define EVENT_LOG_COUNT         8

typedef struct {
    uint64_t ts[RATE_RING_SIZE];
    uint32_t head;
    uint32_t count;
} rate_bucket_t;

typedef struct {
    uint64_t ts[RATE_LIMIT_DENY_TX];
    uint32_t head;
    uint32_t count;
} reply_limit_t;

typedef struct {
    /* Vehicle telemetry */
    uint16_t speed_x10;
    int      has_speed;
    uint64_t last_speed_ns;
    uint8_t  gear;
    uint16_t rpm;
    uint8_t  brake;
    uint8_t  door_unlocked; /* 0 = LOCKED, 1 = UNLOCKED */

    /* v2.0 Policy: Per-ID seq replay protection */
    int      has_door_seq;
    uint8_t  last_door_seq;
    int      has_uwb_seq;
    uint8_t  last_uwb_seq;

    /* v2.0 Policy: One-time UWB authorization token & live ranging telemetry */
    int      has_uwb;
    int      uwb_welcome_notified;
    int      uwb_auth_valid;
    uint64_t uwb_auth_issued_ns;
    uint16_t uwb_last_dist_cm;
    int8_t   uwb_last_rssi_dbm;
    uint8_t  uwb_last_zone;

    /* Last arbitration decision (for dashboard visibility) */
    uint32_t last_arb_id;
    uint8_t  last_arb_seq;
    uint8_t  last_arb_decision;
    uint8_t  last_arb_reason;
    uint32_t arb_allow_count;
    uint32_t arb_deny_count;

    /* Security & counters */
    uint32_t total_frames;
    uint32_t valid_frames;
    uint32_t alert_unknown_id;
    uint32_t alert_unsafe_unlock;
    uint32_t alert_speed_spoof;
    uint32_t alert_flood_dos;
    uint32_t alert_policy_deny;
    uint32_t last_alert;
    uint64_t last_alert_ns;
    uint32_t msg_rate_1s;

    /* Global rate ring (for display) */
    uint64_t global_ts[GLOBAL_RATE_RING_SIZE];
    uint32_t global_head;
    uint32_t global_count;

    /* Per-ID rate buckets */
    rate_bucket_t bucket_100;
    rate_bucket_t bucket_101;
    rate_bucket_t bucket_200;
    rate_bucket_t bucket_210;
    rate_bucket_t bucket_unknown;

    /* Rate-limit DENY / Alert TX throttle (<= 2 msg/s per ID) */
    reply_limit_t rl_tx_200;
    reply_limit_t rl_tx_210;
    reply_limit_t rl_tx_600;

    /* Self-healing telemetry (3-stage latency + crash/hang) */
    uint32_t drv_restart_count;
    uint32_t drv_crash_count;
    uint32_t drv_hang_count;
    uint32_t drv_pid;
    uint16_t last_fault_type;
    double   last_detect_ms;
    double   last_spawn_ms;
    double   last_ready_ms;
    double   last_e2e_rx_ms;

    uint64_t pending_fault_ns;
    int      recovery_awaiting_ready;
    int      recovery_awaiting_rx;
    uint32_t pending_ready_pid;
    uint64_t pending_ready_ns;

    /* Recent event ring */
    char     events[EVENT_LOG_COUNT][128];
    int      event_head;
    int      event_count;

    uint64_t start_ns;
} guard_state_t;

void        guard_policy_init(guard_state_t *st, uint64_t start_ns);
const char *guard_reason_to_str(uint8_t reason);
const char *guard_alert_to_str(uint32_t alert);
const char *guard_gear_to_str(uint8_t gear);
uint32_t    guard_total_alerts(const guard_state_t *st);

void guard_policy_process_frame(guard_state_t *st, const can_frame_msg_t *f,
                                uint64_t now_ns, guard_reply_t *reply);

void guard_policy_on_recovery_report(guard_state_t *st, const recovery_report_msg_t *r,
                                     uint64_t now_ns);

void guard_policy_on_drv_ready(guard_state_t *st, const drv_ready_msg_t *m,
                               uint64_t now_ns);

size_t guard_policy_format_snapshot(const guard_state_t *st, uint64_t now_ns,
                                    char *buf, size_t cap);

#endif /* GUARD_POLICY_H */
