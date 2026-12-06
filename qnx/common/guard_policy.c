#include "guard_policy.h"

#include <stdio.h>
#include <string.h>

const char *guard_gear_to_str(uint8_t g) {
    switch (g) {
        case GEAR_P: return "P";
        case GEAR_R: return "R";
        case GEAR_N: return "N";
        case GEAR_D: return "D";
        default:     return "?";
    }
}

const char *guard_alert_to_str(uint32_t a) {
    switch (a) {
        case ALERT_NONE:               return "NORMAL";
        case ALERT_UNKNOWN_ID:         return "UNKNOWN_ID";
        case ALERT_UNSAFE_DOOR_UNLOCK: return "SAFE_LOCK";
        case ALERT_SPEED_SPOOF:        return "SPOOF_ALERT";
        case ALERT_FLOOD_DOS:          return "FLOOD_ALERT";
        case ALERT_POLICY_DENY:        return "POLICY_DENY";
        default:                       return "ALERT";
    }
}

const char *guard_reason_to_str(uint8_t reason) {
    switch (reason) {
        case REASON_OK:                      return "OK";
        case REASON_ERR_FORMAT:              return "ERR_FORMAT";
        case REASON_DUP_SEQ:                 return "DUP_SEQ";
        case REASON_TELEMETRY_STALE:         return "TELEMETRY_STALE";
        case REASON_UNSAFE_VEHICLE_STATE:    return "UNSAFE_VEHICLE_STATE";
        case REASON_AUTH_MISSING_OR_EXPIRED: return "AUTH_MISSING_OR_EXPIRED";
        case REASON_UWB_DIST_EXCEEDED:       return "UWB_DIST_EXCEEDED";
        case REASON_UWB_RSSI_MISMATCH:       return "UWB_RSSI_MISMATCH";
        case REASON_UWB_AUTH_FLAG_INVALID:   return "UWB_AUTH_FLAG_INVALID";
        case REASON_RATE_LIMITED:            return "RATE_LIMITED";
        default:                             return "UNKNOWN_REASON";
    }
}

uint32_t guard_total_alerts(const guard_state_t *st) {
    return st->alert_unknown_id +
           st->alert_unsafe_unlock +
           st->alert_speed_spoof +
           st->alert_flood_dos +
           st->alert_policy_deny;
}

static void push_event(guard_state_t *st, uint64_t now_ns, const char *msg) {
    double uptime_s = (now_ns >= st->start_ns)
                          ? (double)(now_ns - st->start_ns) / 1e9
                          : 0.0;
    snprintf(st->events[st->event_head],
             sizeof(st->events[0]),
             "[%7.2fs] %s", uptime_s, msg);
    st->event_head = (st->event_head + 1) % EVENT_LOG_COUNT;
    if (st->event_count < EVENT_LOG_COUNT) {
        st->event_count++;
    }
}

static uint32_t update_global_rate(guard_state_t *st, uint64_t now_ns) {
    st->global_ts[st->global_head] = now_ns;
    st->global_head = (st->global_head + 1u) % GLOBAL_RATE_RING_SIZE;
    if (st->global_count < GLOBAL_RATE_RING_SIZE) {
        st->global_count++;
    }

    uint32_t in_window = 0;
    for (uint32_t i = 0; i < st->global_count; i++) {
        uint64_t t = st->global_ts[i];
        if (now_ns >= t && (now_ns - t) <= RATE_WINDOW_NS) {
            in_window++;
        }
    }
    st->msg_rate_1s = in_window;
    return in_window;
}

static uint32_t update_bucket_rate(rate_bucket_t *b, uint64_t now_ns) {
    b->ts[b->head] = now_ns;
    b->head = (b->head + 1u) % RATE_RING_SIZE;
    if (b->count < RATE_RING_SIZE) {
        b->count++;
    }

    uint32_t in_window = 0;
    for (uint32_t i = 0; i < b->count; i++) {
        uint64_t t = b->ts[i];
        if (now_ns >= t && (now_ns - t) <= RATE_WINDOW_NS) {
            in_window++;
        }
    }
    return in_window;
}

static int allow_rate_limit_tx(reply_limit_t *rl, uint64_t now_ns) {
    uint32_t recent = 0;
    for (uint32_t i = 0; i < rl->count; i++) {
        uint64_t t = rl->ts[i];
        if (now_ns >= t && (now_ns - t) <= RATE_WINDOW_NS) {
            recent++;
        }
    }
    if (recent >= RATE_LIMIT_DENY_TX) {
        return 0;
    }
    rl->ts[rl->head] = now_ns;
    rl->head = (rl->head + 1u) % RATE_LIMIT_DENY_TX;
    if (rl->count < RATE_LIMIT_DENY_TX) {
        rl->count++;
    }
    return 1;
}

static void set_tx_response(guard_state_t *st, guard_reply_t *reply,
                            uint32_t rsp_id, uint8_t seq, uint8_t subcmd,
                            uint8_t decision, uint8_t reason) {
    reply->has_tx_frame = 1u;
    reply->tx_can_id    = rsp_id;
    reply->tx_dlc       = 4u;
    reply->tx_data[0]   = seq;
    reply->tx_data[1]   = subcmd;
    reply->tx_data[2]   = decision;
    reply->tx_data[3]   = reason;

    st->last_arb_id       = rsp_id;
    st->last_arb_seq      = seq;
    st->last_arb_decision = decision;
    st->last_arb_reason   = reason;
    if (decision == DECISION_ALLOW) {
        st->arb_allow_count++;
    } else {
        st->arb_deny_count++;
    }
}

static void set_tx_alert_notify(guard_state_t *st, guard_reply_t *reply,
                                uint64_t now_ns, uint8_t alert_type,
                                uint32_t src_can_id, uint8_t sub_reason) {
    if (!allow_rate_limit_tx(&st->rl_tx_600, now_ns)) {
        return;
    }
    reply->has_tx_frame = 1u;
    reply->tx_can_id    = CAN_ID_GUARD_NTF;
    reply->tx_dlc       = 4u;
    reply->tx_data[0]   = alert_type;
    reply->tx_data[1]   = (uint8_t)((src_can_id >> 8) & 0xFFu);
    reply->tx_data[2]   = (uint8_t)(src_can_id & 0xFFu);
    reply->tx_data[3]   = sub_reason;
}

static void mark_e2e_rx_if_pending(guard_state_t *st, uint64_t now_ns) {
    if (st->recovery_awaiting_rx && now_ns >= st->pending_fault_ns) {
        st->last_e2e_rx_ms = (double)(now_ns - st->pending_fault_ns) / 1e6;
        st->recovery_awaiting_rx = 0;
        char logbuf[112];
        snprintf(logbuf, sizeof(logbuf),
                 "SELF-HEAL E2E: spawn=%.2fms ready=%.2fms e2e_rx=%.2fms",
                 st->last_spawn_ms, st->last_ready_ms, st->last_e2e_rx_ms);
        push_event(st, now_ns, logbuf);
    }
}

void guard_policy_init(guard_state_t *st, uint64_t start_ns) {
    memset(st, 0, sizeof(*st));
    st->start_ns = start_ns;
    push_event(st, start_ns, "can_guard_resmgr v2.0 started (/dev/can_guard ready)");
}

void guard_policy_on_recovery_report(guard_state_t *st, const recovery_report_msg_t *r,
                                     uint64_t now_ns) {
    st->drv_restart_count = r->restart_count;
    st->drv_pid           = r->child_pid;

    char logbuf[112];
    if (r->restart_count == 0) {
        snprintf(logbuf, sizeof(logbuf),
                 "ha_supervisor online: monitoring can_rx_drv (pid=%u)",
                 r->child_pid);
        push_event(st, now_ns, logbuf);
        return;
    }

    st->last_fault_type = r->fault_type;
    st->last_detect_ms  = r->detect_ms;
    st->last_spawn_ms   = r->spawn_ms;
    st->last_ready_ms   = 0.0;
    st->last_e2e_rx_ms  = 0.0;
    st->pending_fault_ns = (r->fault_ns != 0) ? r->fault_ns : now_ns;
    st->recovery_awaiting_ready = 1;
    st->recovery_awaiting_rx    = 1;

    if (r->fault_type == FAULT_HANG) {
        st->drv_hang_count++;
    } else {
        st->drv_crash_count++;
    }

    /* Handle out-of-order MSG_DRV_READY if child reported ready before supervisor */
    if (st->pending_ready_pid == r->child_pid &&
        st->pending_ready_ns >= st->pending_fault_ns) {
        st->last_ready_ms = (double)(st->pending_ready_ns - st->pending_fault_ns) / 1e6;
        st->recovery_awaiting_ready = 0;
    }

    if (r->fault_type == FAULT_HANG) {
        snprintf(logbuf, sizeof(logbuf),
                 "SELF-HEAL(HANG): respawn #%u pid=%u detect=%.1fms spawn=%.2fms",
                 r->restart_count, r->child_pid, r->detect_ms, r->spawn_ms);
    } else {
        snprintf(logbuf, sizeof(logbuf),
                 "SELF-HEAL(CRASH): respawn #%u pid=%u spawn=%.2fms",
                 r->restart_count, r->child_pid, r->spawn_ms);
    }
    push_event(st, now_ns, logbuf);
}

void guard_policy_on_drv_ready(guard_state_t *st, const drv_ready_msg_t *m,
                               uint64_t now_ns) {
    uint64_t ready_ns = (m->ready_ns != 0) ? m->ready_ns : now_ns;
    st->pending_ready_pid = m->child_pid;
    st->pending_ready_ns  = ready_ns;

    if (st->recovery_awaiting_ready &&
        m->child_pid == st->drv_pid &&
        ready_ns >= st->pending_fault_ns) {
        st->last_ready_ms = (double)(ready_ns - st->pending_fault_ns) / 1e6;
        st->recovery_awaiting_ready = 0;
    }
}

static const char *uwb_zone_to_str(uint8_t zone) {
    switch (zone) {
        case UWB_ZONE_DRIVER:   return "DRIVER";
        case UWB_ZONE_TRUNK:    return "TRUNK";
        case UWB_ZONE_APPROACH: return "APPROACH";
        default:                return "UNKNOWN";
    }
}

static int is_seq_valid_forward(int has_last, uint8_t last_seq, uint8_t seq) {
    if (!has_last) {
        return 1;
    }
    /* 8-bit unsigned forward window (1..127); rejects duplicate (0) and stale (128..255) */
    uint8_t delta = (uint8_t)(seq - last_seq);
    return (delta >= 1u && delta <= 127u);
}

static void handle_uwb_auth(guard_state_t *st, const can_frame_msg_t *f,
                            uint64_t now_ns, guard_reply_t *reply) {
    char logbuf[112];
    uint8_t seq = (f->dlc >= 1u) ? f->data[0] : 0u;

    if (f->dlc < 6u) {
        st->alert_policy_deny++;
        st->last_alert    = ALERT_POLICY_DENY;
        st->last_alert_ns = now_ns;
        set_tx_response(st, reply, CAN_ID_UWB_RSP, seq, UWB_RSP_SUBCMD,
                        DECISION_DENY, REASON_ERR_FORMAT);
        snprintf(logbuf, sizeof(logbuf),
                 "UWB DENY(ERR_FORMAT): dlc=%u < 6", f->dlc);
        push_event(st, now_ns, logbuf);
        reply->status = ALERT_POLICY_DENY;
        return;
    }

    if (!is_seq_valid_forward(st->has_uwb_seq, st->last_uwb_seq, seq)) {
        st->alert_policy_deny++;
        st->last_alert    = ALERT_POLICY_DENY;
        st->last_alert_ns = now_ns;
        set_tx_response(st, reply, CAN_ID_UWB_RSP, seq, UWB_RSP_SUBCMD,
                        DECISION_DENY, REASON_DUP_SEQ);
        snprintf(logbuf, sizeof(logbuf),
                 "UWB DENY(DUP_SEQ): seq=0x%02X dup/out-of-order", seq);
        push_event(st, now_ns, logbuf);
        reply->status = ALERT_POLICY_DENY;
        return;
    }
    st->has_uwb_seq  = 1;
    st->last_uwb_seq = seq;

    uint16_t dist_cm  = (uint16_t)(((uint16_t)f->data[1] << 8) | f->data[2]);
    int8_t   rssi_dbm = (int8_t)f->data[3];
    uint8_t  auth_flg = f->data[4];
    uint8_t  zone     = f->data[5];

    st->has_uwb           = 1;
    st->uwb_last_dist_cm  = dist_cm;
    st->uwb_last_rssi_dbm = rssi_dbm;
    st->uwb_last_zone     = zone;

    if (dist_cm > UWB_WELCOME_DIST_CM) {
        st->uwb_welcome_notified = 0;
    } else if (!st->uwb_welcome_notified && dist_cm > UWB_MAX_DIST_CM) {
        st->uwb_welcome_notified = 1;
        snprintf(logbuf, sizeof(logbuf),
                 "WELCOME_ZONE (<10m): owner approaching %.2fm (%ddBm)",
                 dist_cm / 100.0, (int)rssi_dbm);
        push_event(st, now_ns, logbuf);
    }

    if (auth_flg != 1u) {
        st->alert_policy_deny++;
        st->last_alert    = ALERT_POLICY_DENY;
        st->last_alert_ns = now_ns;
        set_tx_response(st, reply, CAN_ID_UWB_RSP, seq, UWB_RSP_SUBCMD,
                        DECISION_DENY, REASON_UWB_AUTH_FLAG_INVALID);
        snprintf(logbuf, sizeof(logbuf),
                 "UWB DENY(AUTH_FLAG_INVALID): seq=0x%02X flag=%u", seq, auth_flg);
        push_event(st, now_ns, logbuf);
        reply->status = ALERT_POLICY_DENY;
        return;
    }

    if (dist_cm > UWB_MAX_DIST_CM) {
        st->alert_policy_deny++;
        st->last_alert    = ALERT_POLICY_DENY;
        st->last_alert_ns = now_ns;
        set_tx_response(st, reply, CAN_ID_UWB_RSP, seq, UWB_RSP_SUBCMD,
                        DECISION_DENY, REASON_UWB_DIST_EXCEEDED);
        snprintf(logbuf, sizeof(logbuf),
                 "UWB DENY(DIST_EXCEEDED): %.2fm (>3.0m) [%s]",
                 dist_cm / 100.0, uwb_zone_to_str(zone));
        push_event(st, now_ns, logbuf);
        reply->status = ALERT_POLICY_DENY;
        return;
    }

    if (dist_cm <= UWB_NEAR_DIST_CM && rssi_dbm < UWB_MIN_NEAR_RSSI_DBM) {
        st->alert_policy_deny++;
        st->last_alert    = ALERT_POLICY_DENY;
        st->last_alert_ns = now_ns;
        set_tx_response(st, reply, CAN_ID_UWB_RSP, seq, UWB_RSP_SUBCMD,
                        DECISION_DENY, REASON_UWB_RSSI_MISMATCH);
        snprintf(logbuf, sizeof(logbuf),
                 "UWB DENY(RSSI_MISMATCH): %.2fm rssi=%ddBm (Relay?)",
                 dist_cm / 100.0, (int)rssi_dbm);
        push_event(st, now_ns, logbuf);
        reply->status = ALERT_POLICY_DENY;
        return;
    }

    /* Issue one-time 3.0s authorization token */
    st->uwb_auth_valid     = 1;
    st->uwb_auth_issued_ns = now_ns;
    st->valid_frames++;
    set_tx_response(st, reply, CAN_ID_UWB_RSP, seq, UWB_RSP_SUBCMD,
                    DECISION_ALLOW, REASON_OK);
    snprintf(logbuf, sizeof(logbuf),
             "UWB ALLOW [%s]: %.2fm %ddBm (TTL 3.0s)",
             uwb_zone_to_str(zone), dist_cm / 100.0, (int)rssi_dbm);
    push_event(st, now_ns, logbuf);
    mark_e2e_rx_if_pending(st, now_ns);
    reply->status = ALERT_NONE;
}

static void handle_door_cmd(guard_state_t *st, const can_frame_msg_t *f,
                            uint64_t now_ns, guard_reply_t *reply) {
    char logbuf[112];
    uint8_t seq = (f->dlc >= 1u) ? f->data[0] : 0u;

    if (f->dlc < 2u) {
        st->alert_policy_deny++;
        st->last_alert    = ALERT_POLICY_DENY;
        st->last_alert_ns = now_ns;
        set_tx_response(st, reply, CAN_ID_DOOR_RSP, seq, 0xFFu,
                        DECISION_DENY, REASON_ERR_FORMAT);
        snprintf(logbuf, sizeof(logbuf),
                 "DOOR DENY(ERR_FORMAT): dlc=%u < 2", f->dlc);
        push_event(st, now_ns, logbuf);
        reply->status = ALERT_POLICY_DENY;
        return;
    }

    uint8_t cmd = f->data[1];
    if (cmd != DOOR_CMD_LOCK && cmd != DOOR_CMD_UNLOCK) {
        st->alert_policy_deny++;
        st->last_alert    = ALERT_POLICY_DENY;
        st->last_alert_ns = now_ns;
        set_tx_response(st, reply, CAN_ID_DOOR_RSP, seq, cmd,
                        DECISION_DENY, REASON_ERR_FORMAT);
        snprintf(logbuf, sizeof(logbuf),
                 "DOOR DENY(ERR_FORMAT): unknown subcmd=0x%02X", cmd);
        push_event(st, now_ns, logbuf);
        reply->status = ALERT_POLICY_DENY;
        return;
    }

    if (!is_seq_valid_forward(st->has_door_seq, st->last_door_seq, seq)) {
        st->alert_policy_deny++;
        st->last_alert    = ALERT_POLICY_DENY;
        st->last_alert_ns = now_ns;
        set_tx_response(st, reply, CAN_ID_DOOR_RSP, seq, cmd,
                        DECISION_DENY, REASON_DUP_SEQ);
        snprintf(logbuf, sizeof(logbuf),
                 "DOOR DENY(DUP_SEQ): seq=0x%02X dup/out-of-order", seq);
        push_event(st, now_ns, logbuf);
        reply->status = ALERT_POLICY_DENY;
        return;
    }
    st->has_door_seq  = 1;
    st->last_door_seq = seq;

    if (cmd == DOOR_CMD_LOCK) {
        st->door_unlocked = 0u;
        st->valid_frames++;
        set_tx_response(st, reply, CAN_ID_DOOR_RSP, seq, DOOR_CMD_LOCK,
                        DECISION_ALLOW, REASON_OK);
        snprintf(logbuf, sizeof(logbuf), "DOOR LOCK ALLOW: seq=0x%02X", seq);
        push_event(st, now_ns, logbuf);
        mark_e2e_rx_if_pending(st, now_ns);
        reply->status = ALERT_NONE;
        return;
    }

    /* cmd == DOOR_CMD_UNLOCK: Check telemetry freshness (Fail-Safe) */
    if (!st->has_speed ||
        now_ns < st->last_speed_ns ||
        (now_ns - st->last_speed_ns) > TELEMETRY_STALE_NS) {
        st->door_unlocked = 0u;
        st->alert_unsafe_unlock++;
        st->last_alert    = ALERT_UNSAFE_DOOR_UNLOCK;
        st->last_alert_ns = now_ns;
        set_tx_response(st, reply, CAN_ID_DOOR_RSP, seq, DOOR_CMD_UNLOCK,
                        DECISION_DENY, REASON_TELEMETRY_STALE);
        snprintf(logbuf, sizeof(logbuf),
                 "DOOR DENY(TELEMETRY_STALE): seq=0x%02X -> SAFE_LOCK", seq);
        push_event(st, now_ns, logbuf);
        reply->status = ALERT_UNSAFE_DOOR_UNLOCK;
        return;
    }

    /* Check vehicle safety state (Park & speed < 5.0 km/h) */
    if (st->gear != GEAR_P || st->speed_x10 >= DOOR_UNLOCK_MAX_SPD_X10) {
        st->door_unlocked = 0u;
        st->alert_unsafe_unlock++;
        st->last_alert    = ALERT_UNSAFE_DOOR_UNLOCK;
        st->last_alert_ns = now_ns;
        set_tx_response(st, reply, CAN_ID_DOOR_RSP, seq, DOOR_CMD_UNLOCK,
                        DECISION_DENY, REASON_UNSAFE_VEHICLE_STATE);
        snprintf(logbuf, sizeof(logbuf),
                 "DOOR DENY(UNSAFE_STATE): Gear=%s Spd=%.1f -> SAFE_LOCK",
                 guard_gear_to_str(st->gear), st->speed_x10 / 10.0);
        push_event(st, now_ns, logbuf);
        reply->status = ALERT_UNSAFE_DOOR_UNLOCK;
        return;
    }

    /* Check one-time UWB authorization token (3.0s TTL) */
    if (!st->uwb_auth_valid ||
        now_ns < st->uwb_auth_issued_ns ||
        (now_ns - st->uwb_auth_issued_ns) > UWB_AUTH_TTL_NS) {
        st->uwb_auth_valid = 0;
        st->door_unlocked  = 0u;
        st->alert_policy_deny++;
        st->last_alert    = ALERT_POLICY_DENY;
        st->last_alert_ns = now_ns;
        set_tx_response(st, reply, CAN_ID_DOOR_RSP, seq, DOOR_CMD_UNLOCK,
                        DECISION_DENY, REASON_AUTH_MISSING_OR_EXPIRED);
        snprintf(logbuf, sizeof(logbuf),
                 "DOOR DENY(AUTH_MISSING_OR_EXPIRED): seq=0x%02X", seq);
        push_event(st, now_ns, logbuf);
        reply->status = ALERT_POLICY_DENY;
        return;
    }

    /* All checks passed: consume one-time token immediately */
    st->uwb_auth_valid = 0;
    st->door_unlocked  = 1u;
    st->valid_frames++;
    set_tx_response(st, reply, CAN_ID_DOOR_RSP, seq, DOOR_CMD_UNLOCK,
                    DECISION_ALLOW, REASON_OK);
    snprintf(logbuf, sizeof(logbuf),
             "DOOR UNLOCK ALLOW: seq=0x%02X (Park + UWB token consumed)", seq);
    push_event(st, now_ns, logbuf);
    mark_e2e_rx_if_pending(st, now_ns);
    reply->status = ALERT_NONE;
}

void guard_policy_process_frame(guard_state_t *st, const can_frame_msg_t *f,
                                uint64_t now_ns, guard_reply_t *reply) {
    char logbuf[112];
    memset(reply, 0, sizeof(*reply));

    /* External spoofed QNX response detection: SLCAN does not echo own TX */
    if (f->can_id == CAN_ID_DOOR_RSP ||
        f->can_id == CAN_ID_UWB_RSP ||
        f->can_id == CAN_ID_GUARD_NTF) {
        st->total_frames++;
        update_global_rate(st, now_ns);
        st->alert_speed_spoof++;
        st->last_alert    = ALERT_SPEED_SPOOF;
        st->last_alert_ns = now_ns;
        snprintf(logbuf, sizeof(logbuf),
                 "SPOOF_ALERT: EXTERNAL RESPONSE_SPOOF 0x%03X", f->can_id);
        push_event(st, now_ns, logbuf);
        set_tx_alert_notify(st, reply, now_ns, ALERT_SPEED_SPOOF,
                            f->can_id, NTF_REASON_RESPONSE_SPOOF);
        reply->status       = ALERT_SPEED_SPOOF;
        reply->total_frames = st->total_frames;
        reply->alert_count  = guard_total_alerts(st);
        return;
    }

    st->total_frames++;
    update_global_rate(st, now_ns);

    /* Per-CAN-ID sliding-window rate limiting */
    if (f->can_id == CAN_ID_SPEED_GEAR) {
        uint32_t r = update_bucket_rate(&st->bucket_100, now_ns);
        if (r > RATE_LIMIT_TELEMETRY) {
            st->alert_flood_dos++;
            st->last_alert    = ALERT_FLOOD_DOS;
            st->last_alert_ns = now_ns;
            if (st->alert_flood_dos == 1u || (st->alert_flood_dos % 20u) == 0u) {
                snprintf(logbuf, sizeof(logbuf),
                         "FLOOD_ALERT: 0x100 rate=%u/s (>%u)", r, RATE_LIMIT_TELEMETRY);
                push_event(st, now_ns, logbuf);
            }
            set_tx_alert_notify(st, reply, now_ns, ALERT_FLOOD_DOS,
                                CAN_ID_SPEED_GEAR, NTF_REASON_FLOOD);
            reply->status       = ALERT_FLOOD_DOS;
            reply->total_frames = st->total_frames;
            reply->alert_count  = guard_total_alerts(st);
            return;
        }
    } else if (f->can_id == CAN_ID_RPM_BRAKE) {
        uint32_t r = update_bucket_rate(&st->bucket_101, now_ns);
        if (r > RATE_LIMIT_TELEMETRY) {
            st->alert_flood_dos++;
            st->last_alert    = ALERT_FLOOD_DOS;
            st->last_alert_ns = now_ns;
            if (st->alert_flood_dos == 1u || (st->alert_flood_dos % 20u) == 0u) {
                snprintf(logbuf, sizeof(logbuf),
                         "FLOOD_ALERT: 0x101 rate=%u/s (>%u)", r, RATE_LIMIT_TELEMETRY);
                push_event(st, now_ns, logbuf);
            }
            set_tx_alert_notify(st, reply, now_ns, ALERT_FLOOD_DOS,
                                CAN_ID_RPM_BRAKE, NTF_REASON_FLOOD);
            reply->status       = ALERT_FLOOD_DOS;
            reply->total_frames = st->total_frames;
            reply->alert_count  = guard_total_alerts(st);
            return;
        }
    } else if (f->can_id == CAN_ID_DOOR_CMD) {
        uint32_t r = update_bucket_rate(&st->bucket_200, now_ns);
        if (r > RATE_LIMIT_CMD) {
            st->alert_flood_dos++;
            st->last_alert    = ALERT_FLOOD_DOS;
            st->last_alert_ns = now_ns;
            if (allow_rate_limit_tx(&st->rl_tx_200, now_ns)) {
                uint8_t seq = (f->dlc >= 1u) ? f->data[0] : 0u;
                uint8_t cmd = (f->dlc >= 2u) ? f->data[1] : 0xFFu;
                set_tx_response(st, reply, CAN_ID_DOOR_RSP, seq, cmd,
                                DECISION_DENY, REASON_RATE_LIMITED);
            }
            if (st->alert_flood_dos == 1u || (st->alert_flood_dos % 10u) == 0u) {
                snprintf(logbuf, sizeof(logbuf),
                         "FLOOD_ALERT: 0x200 rate=%u/s (>%u)", r, RATE_LIMIT_CMD);
                push_event(st, now_ns, logbuf);
            }
            reply->status       = ALERT_FLOOD_DOS;
            reply->total_frames = st->total_frames;
            reply->alert_count  = guard_total_alerts(st);
            return;
        }
    } else if (f->can_id == CAN_ID_UWB_AUTH) {
        uint32_t r = update_bucket_rate(&st->bucket_210, now_ns);
        if (r > RATE_LIMIT_CMD) {
            st->alert_flood_dos++;
            st->last_alert    = ALERT_FLOOD_DOS;
            st->last_alert_ns = now_ns;
            if (allow_rate_limit_tx(&st->rl_tx_210, now_ns)) {
                uint8_t seq = (f->dlc >= 1u) ? f->data[0] : 0u;
                set_tx_response(st, reply, CAN_ID_UWB_RSP, seq, UWB_RSP_SUBCMD,
                                DECISION_DENY, REASON_RATE_LIMITED);
            }
            if (st->alert_flood_dos == 1u || (st->alert_flood_dos % 10u) == 0u) {
                snprintf(logbuf, sizeof(logbuf),
                         "FLOOD_ALERT: 0x210 rate=%u/s (>%u)", r, RATE_LIMIT_CMD);
                push_event(st, now_ns, logbuf);
            }
            reply->status       = ALERT_FLOOD_DOS;
            reply->total_frames = st->total_frames;
            reply->alert_count  = guard_total_alerts(st);
            return;
        }
    } else {
        /* Unknown CAN ID: no 0x4xx reflection; emit rate-limited 0x600 notify */
        uint32_t r = update_bucket_rate(&st->bucket_unknown, now_ns);
        st->alert_unknown_id++;
        st->last_alert    = (r > RATE_LIMIT_UNKNOWN) ? ALERT_FLOOD_DOS : ALERT_UNKNOWN_ID;
        st->last_alert_ns = now_ns;
        if (r > RATE_LIMIT_UNKNOWN) {
            st->alert_flood_dos++;
            if (st->alert_flood_dos == 1u || (st->alert_flood_dos % 10u) == 0u) {
                snprintf(logbuf, sizeof(logbuf),
                         "FLOOD_ALERT: UNKNOWN IDs rate=%u/s (last=0x%03X)", r, f->can_id);
                push_event(st, now_ns, logbuf);
            }
            set_tx_alert_notify(st, reply, now_ns, ALERT_FLOOD_DOS,
                                f->can_id, NTF_REASON_FLOOD);
            reply->status = ALERT_FLOOD_DOS;
        } else {
            snprintf(logbuf, sizeof(logbuf),
                     "BLOCKED UNKNOWN_ID: 0x%03X (dlc=%u, silent drop)", f->can_id, f->dlc);
            push_event(st, now_ns, logbuf);
            set_tx_alert_notify(st, reply, now_ns, ALERT_UNKNOWN_ID,
                                f->can_id, NTF_REASON_UNKNOWN_ID);
            reply->status = ALERT_UNKNOWN_ID;
        }
        reply->total_frames = st->total_frames;
        reply->alert_count  = guard_total_alerts(st);
        return;
    }

    /* Dispatch whitelisted IDs */
    if (f->can_id == CAN_ID_SPEED_GEAR) {
        if (f->dlc < 3u) {
            st->alert_speed_spoof++;
            st->last_alert    = ALERT_SPEED_SPOOF;
            st->last_alert_ns = now_ns;
            snprintf(logbuf, sizeof(logbuf),
                     "BLOCKED 0x100: invalid dlc=%u (<3)", f->dlc);
            push_event(st, now_ns, logbuf);
            set_tx_alert_notify(st, reply, now_ns, ALERT_SPEED_SPOOF,
                                CAN_ID_SPEED_GEAR, NTF_REASON_INVALID_FORMAT);
            reply->status = ALERT_SPEED_SPOOF;
        } else {
            uint16_t spd_x10 = (uint16_t)(((uint16_t)f->data[0] << 8) | f->data[1]);
            uint8_t  gear    = f->data[2];

            if (spd_x10 > SPEED_MAX_VALID_X10 || gear > GEAR_D) {
                st->alert_speed_spoof++;
                st->last_alert    = ALERT_SPEED_SPOOF;
                st->last_alert_ns = now_ns;
                snprintf(logbuf, sizeof(logbuf),
                         "BLOCKED SPOOF: spd=%.1f km/h gear=%u out of range",
                         spd_x10 / 10.0, gear);
                push_event(st, now_ns, logbuf);
                set_tx_alert_notify(st, reply, now_ns, ALERT_SPEED_SPOOF,
                                    CAN_ID_SPEED_GEAR, NTF_REASON_INVALID_FORMAT);
                reply->status = ALERT_SPEED_SPOOF;
            } else if (st->has_speed &&
                       now_ns >= st->last_speed_ns &&
                       (now_ns - st->last_speed_ns) < SPEED_JUMP_WINDOW_NS) {
                uint16_t diff = (spd_x10 > st->speed_x10)
                                    ? (uint16_t)(spd_x10 - st->speed_x10)
                                    : (uint16_t)(st->speed_x10 - spd_x10);
                /* Max plausible change = margin + accel * dt, capped by the
                 * absolute single-step limit. */
                uint64_t dt_ns = now_ns - st->last_speed_ns;
                uint64_t allowed = SPEED_ACCEL_MARGIN_X10 +
                                   (SPEED_ACCEL_MAX_X10_S * dt_ns) / 1000000000ULL;
                if (allowed > SPEED_JUMP_MAX_X10) {
                    allowed = SPEED_JUMP_MAX_X10;
                }
                if (diff > allowed) {
                    st->alert_speed_spoof++;
                    st->last_alert    = ALERT_SPEED_SPOOF;
                    st->last_alert_ns = now_ns;
                    snprintf(logbuf, sizeof(logbuf),
                             "BLOCKED SPOOF: jump %.1f -> %.1f km/h in %llu ms",
                             st->speed_x10 / 10.0, spd_x10 / 10.0,
                             (unsigned long long)(dt_ns / 1000000ULL));
                    push_event(st, now_ns, logbuf);
                    set_tx_alert_notify(st, reply, now_ns, ALERT_SPEED_SPOOF,
                                        CAN_ID_SPEED_GEAR, NTF_REASON_SPEED_JUMP);
                    reply->status = ALERT_SPEED_SPOOF;
                } else {
                    st->speed_x10     = spd_x10;
                    st->gear          = gear;
                    st->has_speed     = 1;
                    st->last_speed_ns = now_ns;
                    st->valid_frames++;
                    mark_e2e_rx_if_pending(st, now_ns);
                    reply->status = ALERT_NONE;
                }
            } else {
                st->speed_x10     = spd_x10;
                st->gear          = gear;
                st->has_speed     = 1;
                st->last_speed_ns = now_ns;
                st->valid_frames++;
                mark_e2e_rx_if_pending(st, now_ns);
                reply->status = ALERT_NONE;
            }
        }
    } else if (f->can_id == CAN_ID_RPM_BRAKE) {
        if (f->dlc >= 3u) {
            uint16_t rpm = (uint16_t)(((uint16_t)f->data[0] << 8) | f->data[1]);
            if (rpm <= RPM_MAX_VALID) {
                st->rpm   = rpm;
                st->brake = f->data[2] ? 1u : 0u;
                st->valid_frames++;
                mark_e2e_rx_if_pending(st, now_ns);
            }
        }
        reply->status = ALERT_NONE;
    } else if (f->can_id == CAN_ID_UWB_AUTH) {
        handle_uwb_auth(st, f, now_ns, reply);
    } else if (f->can_id == CAN_ID_DOOR_CMD) {
        handle_door_cmd(st, f, now_ns, reply);
    }

    reply->total_frames = st->total_frames;
    reply->alert_count  = guard_total_alerts(st);
}

size_t guard_policy_format_snapshot(const guard_state_t *st, uint64_t now_ns,
                                    char *buf, size_t cap) {
    uint32_t total_alerts = guard_total_alerts(st);
    double uptime_s = (now_ns >= st->start_ns)
                          ? (double)(now_ns - st->start_ns) / 1e9
                          : 0.0;

    uint32_t display_status = st->last_alert;
    if (display_status != ALERT_NONE &&
        now_ns >= st->last_alert_ns &&
        (now_ns - st->last_alert_ns) >= ALERT_HOLD_NS) {
        display_status = ALERT_NONE;
    }

    const char *telem_str = "STALE";
    if (st->has_speed &&
        now_ns >= st->last_speed_ns &&
        (now_ns - st->last_speed_ns) <= TELEMETRY_STALE_NS) {
        telem_str = "FRESH";
    }

    char uwb_range_str[48];
    if (st->has_uwb) {
        const char *tag = (st->uwb_last_dist_cm <= UWB_MAX_DIST_CM)
                              ? uwb_zone_to_str(st->uwb_last_zone)
                              : ((st->uwb_last_dist_cm <= UWB_WELCOME_DIST_CM) ? "WELCOME" : "FAR");
        snprintf(uwb_range_str, sizeof(uwb_range_str), "%.2fm (%ddBm) [%s]",
                 st->uwb_last_dist_cm / 100.0, (int)st->uwb_last_rssi_dbm, tag);
    } else {
        snprintf(uwb_range_str, sizeof(uwb_range_str), "NONE");
    }

    char uwb_str[48];
    if (st->uwb_auth_valid &&
        now_ns >= st->uwb_auth_issued_ns &&
        (now_ns - st->uwb_auth_issued_ns) <= UWB_AUTH_TTL_NS) {
        double rem_s = (double)(UWB_AUTH_TTL_NS - (now_ns - st->uwb_auth_issued_ns)) / 1e9;
        snprintf(uwb_str, sizeof(uwb_str), "VALID(%.1fs)", rem_s);
    } else {
        snprintf(uwb_str, sizeof(uwb_str), "NONE");
    }

    char last_arb_str[64];
    if (st->last_arb_id != 0u) {
        snprintf(last_arb_str, sizeof(last_arb_str), "0x%03X seq=%02X %s(%s)",
                 st->last_arb_id, st->last_arb_seq,
                 (st->last_arb_decision == DECISION_ALLOW) ? "ALLOW" : "DENY",
                 guard_reason_to_str(st->last_arb_reason));
    } else {
        snprintf(last_arb_str, sizeof(last_arb_str), "NONE");
    }

    const char *fault_str = "NONE";
    if (st->last_fault_type == FAULT_CRASH) fault_str = "CRASH";
    else if (st->last_fault_type == FAULT_HANG) fault_str = "HANG";

    int n = snprintf(
        buf, cap,
        "STATUS=%s\n"
        "UPTIME_S=%.1f\n"
        "TELEMETRY=%s\n"
        "SPEED_KMH=%.1f\n"
        "GEAR=%s\n"
        "RPM=%u\n"
        "BRAKE=%s\n"
        "DOOR=%s\n"
        "UWB_RANGE=%s\n"
        "UWB_AUTH=%s\n"
        "LAST_ARB=%s\n"
        "ARB_ALLOW=%u\n"
        "ARB_DENY=%u\n"
        "TOTAL_FRAMES=%u\n"
        "VALID_FRAMES=%u\n"
        "MSG_RATE_1S=%u\n"
        "ALERTS_TOTAL=%u\n"
        "ALERT_UNKNOWN_ID=%u\n"
        "ALERT_UNSAFE_UNLOCK=%u\n"
        "ALERT_SPEED_SPOOF=%u\n"
        "ALERT_FLOOD_DOS=%u\n"
        "ALERT_POLICY_DENY=%u\n"
        "DRV_RESTARTS=%u\n"
        "DRV_CRASHES=%u\n"
        "DRV_HANGS=%u\n"
        "DRV_PID=%u\n"
        "LAST_FAULT=%s\n"
        "LAST_DETECT_MS=%.2f\n"
        "LAST_SPAWN_MS=%.2f\n"
        "LAST_READY_MS=%.2f\n"
        "LAST_E2E_RX_MS=%.2f\n"
        "EVENTS_BEGIN\n",
        guard_alert_to_str(display_status),
        uptime_s,
        telem_str,
        st->speed_x10 / 10.0,
        guard_gear_to_str(st->gear),
        st->rpm,
        st->brake ? "PRESSED" : "RELEASED",
        st->door_unlocked ? "UNLOCKED" : "LOCKED",
        uwb_range_str,
        uwb_str,
        last_arb_str,
        st->arb_allow_count,
        st->arb_deny_count,
        st->total_frames,
        st->valid_frames,
        st->msg_rate_1s,
        total_alerts,
        st->alert_unknown_id,
        st->alert_unsafe_unlock,
        st->alert_speed_spoof,
        st->alert_flood_dos,
        st->alert_policy_deny,
        st->drv_restart_count,
        st->drv_crash_count,
        st->drv_hang_count,
        st->drv_pid,
        fault_str,
        st->last_detect_ms,
        st->last_spawn_ms,
        st->last_ready_ms,
        st->last_e2e_rx_ms);

    if (n < 0 || (size_t)n >= cap) {
        return cap > 0 ? cap - 1 : 0;
    }

    size_t pos = (size_t)n;
    int start_idx = (st->event_count < EVENT_LOG_COUNT) ? 0 : st->event_head;
    for (int i = 0; i < st->event_count; i++) {
        int idx = (start_idx + i) % EVENT_LOG_COUNT;
        int w = snprintf(buf + pos, cap - pos, "%s\n", st->events[idx]);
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
