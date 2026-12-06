#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "../qnx/common/can_ipc.h"
#include "../qnx/common/guard_policy.h"
#include "../qnx/common/slcan_codec.h"

#define SEC(x) ((uint64_t)(x) * 1000000000ULL)
#define MS(x)  ((uint64_t)(x) * 1000000ULL)

static can_frame_msg_t make_speed_gear(uint16_t spd_x10, uint8_t gear) {
    can_frame_msg_t f;
    memset(&f, 0, sizeof(f));
    f.type    = MSG_CAN_FRAME;
    f.can_id  = CAN_ID_SPEED_GEAR;
    f.dlc     = 3;
    f.data[0] = (uint8_t)((spd_x10 >> 8) & 0xFFu);
    f.data[1] = (uint8_t)(spd_x10 & 0xFFu);
    f.data[2] = gear;
    return f;
}

static can_frame_msg_t make_uwb(uint8_t seq, uint16_t dist_cm, int8_t rssi, uint8_t flag, uint8_t dlc) {
    can_frame_msg_t f;
    memset(&f, 0, sizeof(f));
    f.type    = MSG_CAN_FRAME;
    f.can_id  = CAN_ID_UWB_AUTH;
    f.dlc     = dlc;
    f.data[0] = seq;
    f.data[1] = (uint8_t)((dist_cm >> 8) & 0xFFu);
    f.data[2] = (uint8_t)(dist_cm & 0xFFu);
    f.data[3] = (uint8_t)rssi;
    f.data[4] = flag;
    f.data[5] = 0x00;
    return f;
}

static can_frame_msg_t make_door(uint8_t seq, uint8_t cmd, uint8_t dlc) {
    can_frame_msg_t f;
    memset(&f, 0, sizeof(f));
    f.type    = MSG_CAN_FRAME;
    f.can_id  = CAN_ID_DOOR_CMD;
    f.dlc     = dlc;
    f.data[0] = seq;
    f.data[1] = cmd;
    return f;
}

static void test_slcan_codec(void) {
    can_frame_msg_t f;
    assert(slcan_parse_line("t1003025803", &f, MS(100)) == 0);
    assert(f.can_id == 0x100u);
    assert(f.dlc == 3u);
    assert(f.data[0] == 0x02u && f.data[1] == 0x58u && f.data[2] == 0x03u);

    char tx[32];
    uint8_t payload[4] = { 0x05u, 0x01u, 0x01u, 0x00u };
    int len = slcan_format_frame(CAN_ID_DOOR_RSP, 4, payload, tx, sizeof(tx));
    assert(len == 14);
    assert(strcmp(tx, "t400405010100\r") == 0);
    printf("[PASS] test_slcan_codec\n");
}

static void test_external_response_spoof_and_unknown_id(void) {
    guard_state_t st;
    guard_reply_t rep;
    guard_policy_init(&st, SEC(1));

    /* External 0x400/0x410 received on bus -> SPOOF_ALERT + 0x600 notify */
    can_frame_msg_t spoof_rsp = { .type = MSG_CAN_FRAME, .can_id = CAN_ID_DOOR_RSP, .dlc = 4 };
    guard_policy_process_frame(&st, &spoof_rsp, SEC(1) + MS(10), &rep);
    assert(st.total_frames == 1u);
    assert(st.alert_speed_spoof == 1u);
    assert(rep.status == ALERT_SPEED_SPOOF);
    assert(rep.has_tx_frame == 1u);
    assert(rep.tx_can_id == CAN_ID_GUARD_NTF);
    assert(rep.tx_data[0] == ALERT_SPEED_SPOOF);
    assert(rep.tx_data[1] == 0x04u && rep.tx_data[2] == 0x00u);
    assert(rep.tx_data[3] == NTF_REASON_RESPONSE_SPOOF);

    /* Unknown ID -> UNKNOWN_ID + 0x600 notify (2nd 0x600 in 1s window) */
    can_frame_msg_t unk = { .type = MSG_CAN_FRAME, .can_id = 0x666u, .dlc = 4 };
    guard_policy_process_frame(&st, &unk, SEC(1) + MS(20), &rep);
    assert(st.total_frames == 2u);
    assert(st.alert_unknown_id == 1u);
    assert(rep.status == ALERT_UNKNOWN_ID);
    assert(rep.has_tx_frame == 1u);
    assert(rep.tx_can_id == CAN_ID_GUARD_NTF);
    assert(rep.tx_data[0] == ALERT_UNKNOWN_ID);
    assert(rep.tx_data[1] == 0x06u && rep.tx_data[2] == 0x66u);
    assert(rep.tx_data[3] == NTF_REASON_UNKNOWN_ID);

    /* 3rd alert within 1s -> 0x600 TX rate-limited (<= 2 msg/s) */
    can_frame_msg_t unk2 = { .type = MSG_CAN_FRAME, .can_id = 0x667u, .dlc = 4 };
    guard_policy_process_frame(&st, &unk2, SEC(1) + MS(30), &rep);
    assert(st.alert_unknown_id == 2u);
    assert(rep.status == ALERT_UNKNOWN_ID);
    assert(rep.has_tx_frame == 0u);
    printf("[PASS] test_external_response_spoof_and_unknown_id\n");
}

static void test_telemetry_stale_and_speed_spoof(void) {
    guard_state_t st;
    guard_reply_t rep;
    guard_policy_init(&st, SEC(1));

    /* Unlock before any 0x100 -> TELEMETRY_STALE */
    can_frame_msg_t unlock1 = make_door(0x01, DOOR_CMD_UNLOCK, 2);
    guard_policy_process_frame(&st, &unlock1, SEC(1) + MS(100), &rep);
    assert(rep.has_tx_frame == 1u);
    assert(rep.tx_can_id == CAN_ID_DOOR_RSP);
    assert(rep.tx_data[2] == DECISION_DENY);
    assert(rep.tx_data[3] == REASON_TELEMETRY_STALE);

    /* Lock is unconditionally allowed even when telemetry is stale */
    can_frame_msg_t lock1 = make_door(0x02, DOOR_CMD_LOCK, 2);
    guard_policy_process_frame(&st, &lock1, SEC(1) + MS(200), &rep);
    assert(rep.tx_data[2] == DECISION_ALLOW);
    assert(rep.tx_data[3] == REASON_OK);

    /* Valid speed 60.0 km/h Gear D */
    can_frame_msg_t spd_ok = make_speed_gear(600, GEAR_D);
    guard_policy_process_frame(&st, &spd_ok, SEC(2), &rep);
    assert(rep.status == ALERT_NONE);

    /* Sudden jump to 210.0 km/h within 2s -> SPOOF */
    can_frame_msg_t spd_jump = make_speed_gear(2100, GEAR_D);
    guard_policy_process_frame(&st, &spd_jump, SEC(2) + MS(100), &rep);
    assert(rep.status == ALERT_SPEED_SPOOF);
    assert(st.speed_x10 == 600u);

    /* Invalid gear 4 -> SPOOF */
    can_frame_msg_t bad_gear = make_speed_gear(600, 4);
    guard_policy_process_frame(&st, &bad_gear, SEC(2) + MS(200), &rep);
    assert(rep.status == ALERT_SPEED_SPOOF);

    /* After > 1000ms without 0x100 -> TELEMETRY_STALE */
    can_frame_msg_t unlock2 = make_door(0x03, DOOR_CMD_UNLOCK, 2);
    guard_policy_process_frame(&st, &unlock2, SEC(3) + MS(100), &rep);
    assert(rep.tx_data[2] == DECISION_DENY);
    assert(rep.tx_data[3] == REASON_TELEMETRY_STALE);
    printf("[PASS] test_telemetry_stale_and_speed_spoof\n");
}

static void test_speed_acceleration_normalization(void) {
    guard_state_t st;
    guard_reply_t rep;
    guard_policy_init(&st, SEC(1));

    can_frame_msg_t s600 = make_speed_gear(600, GEAR_D);
    guard_policy_process_frame(&st, &s600, SEC(2), &rep);
    assert(rep.status == ALERT_NONE);

    /* 20 km/h drop in 100 ms (< 25 km/h step cap but > 9.3 km/h allowed) -> SPOOF */
    can_frame_msg_t s400 = make_speed_gear(400, GEAR_D);
    guard_policy_process_frame(&st, &s400, SEC(2) + MS(100), &rep);
    assert(rep.status == ALERT_SPEED_SPOOF);
    assert(st.speed_x10 == 600u);

    /* Gentle 3 km/h step in 100 ms -> OK */
    can_frame_msg_t s630 = make_speed_gear(630, GEAR_D);
    guard_policy_process_frame(&st, &s630, SEC(2) + MS(200), &rep);
    assert(rep.status == ALERT_NONE);
    assert(st.speed_x10 == 630u);

    /* Same 20 km/h change but over 1 s (allowed 48 -> capped 25) -> OK */
    can_frame_msg_t s830 = make_speed_gear(830, GEAR_D);
    guard_policy_process_frame(&st, &s830, SEC(3) + MS(200), &rep);
    assert(rep.status == ALERT_NONE);
    assert(st.speed_x10 == 830u);

    /* Absolute single-step cap still applies even after long gap (<2 s) */
    can_frame_msg_t s1130 = make_speed_gear(1130, GEAR_D);
    guard_policy_process_frame(&st, &s1130, SEC(4) + MS(100), &rep);
    assert(rep.status == ALERT_SPEED_SPOOF);
    assert(st.speed_x10 == 830u);
    printf("[PASS] test_speed_acceleration_normalization\n");
}

static void test_uwb_and_door_arbitration_lifecycle(void) {
    guard_state_t st;
    guard_reply_t rep;
    guard_policy_init(&st, SEC(10));

    /* Set vehicle parked (0 km/h, Gear P) */
    can_frame_msg_t parked = make_speed_gear(0, GEAR_P);
    guard_policy_process_frame(&st, &parked, SEC(10) + MS(100), &rep);
    assert(rep.status == ALERT_NONE);

    /* UWB DLC < 6 -> ERR_FORMAT */
    can_frame_msg_t uwb_short = make_uwb(0x01, 100, -55, 1, 4);
    guard_policy_process_frame(&st, &uwb_short, SEC(10) + MS(110), &rep);
    assert(rep.tx_can_id == CAN_ID_UWB_RSP);
    assert(rep.tx_data[2] == DECISION_DENY && rep.tx_data[3] == REASON_ERR_FORMAT);

    /* UWB auth_flag != 1 -> AUTH_FLAG_INVALID */
    can_frame_msg_t uwb_noflag = make_uwb(0x01, 100, -55, 0, 6);
    guard_policy_process_frame(&st, &uwb_noflag, SEC(10) + MS(120), &rep);
    assert(rep.tx_data[2] == DECISION_DENY && rep.tx_data[3] == REASON_UWB_AUTH_FLAG_INVALID);

    /* UWB dist > 300 cm (e.g. 8.5m within 10m welcome zone) -> DIST_EXCEEDED + WELCOME */
    can_frame_msg_t uwb_far = make_uwb(0x02, 850, -75, 1, 6);
    guard_policy_process_frame(&st, &uwb_far, SEC(10) + MS(130), &rep);
    assert(rep.tx_data[2] == DECISION_DENY && rep.tx_data[3] == REASON_UWB_DIST_EXCEEDED);
    assert(st.uwb_welcome_notified == 1);
    char snap_w[4096];
    guard_policy_format_snapshot(&st, SEC(10) + MS(135), snap_w, sizeof(snap_w));
    assert(strstr(snap_w, "UWB_RANGE=8.50m (-75dBm) [WELCOME]\n") != NULL);

    /* UWB dist <= 150 cm & rssi < -85 -> RSSI_MISMATCH */
    can_frame_msg_t uwb_relay = make_uwb(0x03, 120, -95, 1, 6);
    guard_policy_process_frame(&st, &uwb_relay, SEC(10) + MS(140), &rep);
    assert(rep.tx_data[2] == DECISION_DENY && rep.tx_data[3] == REASON_UWB_RSSI_MISMATCH);

    /* Valid UWB auth -> ALLOW & issue 3s token */
    can_frame_msg_t uwb_ok = make_uwb(0x04, 120, -55, 1, 6);
    guard_policy_process_frame(&st, &uwb_ok, SEC(10) + MS(150), &rep);
    assert(rep.tx_data[2] == DECISION_ALLOW && rep.tx_data[3] == REASON_OK);
    assert(st.uwb_auth_valid == 1);

    /* Replay same UWB seq=0x04 -> DUP_SEQ */
    guard_policy_process_frame(&st, &uwb_ok, SEC(10) + MS(160), &rep);
    assert(rep.tx_data[2] == DECISION_DENY && rep.tx_data[3] == REASON_DUP_SEQ);

    /* Door UNLOCK with seq=0xFF -> ALLOW and consume token */
    can_frame_msg_t unlock_ff = make_door(0xFF, DOOR_CMD_UNLOCK, 2);
    guard_policy_process_frame(&st, &unlock_ff, SEC(10) + MS(200), &rep);
    assert(rep.tx_can_id == CAN_ID_DOOR_RSP);
    assert(rep.tx_data[0] == 0xFFu && rep.tx_data[1] == DOOR_CMD_UNLOCK);
    assert(rep.tx_data[2] == DECISION_ALLOW && rep.tx_data[3] == REASON_OK);
    assert(st.door_unlocked == 1u);
    assert(st.uwb_auth_valid == 0); /* Consumed! */

    /* Second UNLOCK with wrapped seq=0x00 (token consumed) -> AUTH_MISSING_OR_EXPIRED */
    can_frame_msg_t unlock_00 = make_door(0x00, DOOR_CMD_UNLOCK, 2);
    guard_policy_process_frame(&st, &unlock_00, SEC(10) + MS(250), &rep);
    assert(rep.tx_data[2] == DECISION_DENY && rep.tx_data[3] == REASON_AUTH_MISSING_OR_EXPIRED);

    /* Replay seq=0x00 -> DUP_SEQ */
    guard_policy_process_frame(&st, &unlock_00, SEC(10) + MS(300), &rep);
    assert(rep.tx_data[2] == DECISION_DENY && rep.tx_data[3] == REASON_DUP_SEQ);

    /* Stale/out-of-order old seq=0xFE (behind 0x00 by 2, delta=254 > 127) -> DUP_SEQ */
    can_frame_msg_t unlock_stale = make_door(0xFE, DOOR_CMD_LOCK, 2);
    guard_policy_process_frame(&st, &unlock_stale, SEC(10) + MS(320), &rep);
    assert(rep.tx_data[2] == DECISION_DENY && rep.tx_data[3] == REASON_DUP_SEQ);

    /* Issue token at t=11.0s, refresh telemetry at t=14.1s, try unlock at t=14.2s (>3s TTL) */
    can_frame_msg_t uwb_ok2 = make_uwb(0x05, 80, -50, 1, 6);
    guard_policy_process_frame(&st, &uwb_ok2, SEC(11), &rep);
    assert(rep.tx_data[2] == DECISION_ALLOW);

    guard_policy_process_frame(&st, &parked, SEC(14) + MS(100), &rep);
    can_frame_msg_t unlock_exp = make_door(0x01, DOOR_CMD_UNLOCK, 2);
    guard_policy_process_frame(&st, &unlock_exp, SEC(14) + MS(200), &rep);
    assert(rep.tx_data[2] == DECISION_DENY && rep.tx_data[3] == REASON_AUTH_MISSING_OR_EXPIRED);
    printf("[PASS] test_uwb_and_door_arbitration_lifecycle\n");
}

static void test_per_id_rate_limit_and_auto_clear(void) {
    guard_state_t st;
    guard_reply_t rep;
    guard_policy_init(&st, SEC(20));

    /* 15 door LOCK frames within 150ms -> first 10 ALLOW, next 5 RATE_LIMITED, TX <= 2 */
    int rl_hits = 0;
    int rl_tx_sent = 0;
    for (int i = 0; i < 15; i++) {
        can_frame_msg_t lock = make_door((uint8_t)(i + 1), DOOR_CMD_LOCK, 2);
        guard_policy_process_frame(&st, &lock, SEC(20) + MS(10 * i), &rep);
        if (i < 10) {
            assert(rep.status == ALERT_NONE);
            assert(rep.has_tx_frame == 1u && rep.tx_data[2] == DECISION_ALLOW);
        } else {
            assert(rep.status == ALERT_FLOOD_DOS);
            rl_hits++;
            if (rep.has_tx_frame) {
                assert(rep.tx_data[2] == DECISION_DENY && rep.tx_data[3] == REASON_RATE_LIMITED);
                rl_tx_sent++;
            }
        }
    }
    assert(rl_hits == 5);
    assert(rl_tx_sent == 2); /* Strict <= 2 msg/s DENY TX throttle */

    /* After 5s quiet, snapshot STATUS auto-clears to NORMAL while counters remain */
    char snap[4096];
    guard_policy_format_snapshot(&st, SEC(26), snap, sizeof(snap));
    assert(strstr(snap, "STATUS=NORMAL\n") != NULL);
    assert(strstr(snap, "ALERT_FLOOD_DOS=5\n") != NULL);
    printf("[PASS] test_per_id_rate_limit_and_auto_clear\n");
}

static void test_three_stage_self_healing_and_state_retention(void) {
    guard_state_t st;
    guard_reply_t rep;
    guard_policy_init(&st, SEC(100));

    can_frame_msg_t parked = make_speed_gear(0, GEAR_P);
    guard_policy_process_frame(&st, &parked, SEC(101), &rep);
    uint32_t frames_before = st.total_frames;

    /* Simulate Hang detection & respawn */
    recovery_report_msg_t r;
    memset(&r, 0, sizeof(r));
    r.type          = MSG_RECOVERY_REPORT;
    r.fault_type    = FAULT_HANG;
    r.restart_count = 1;
    r.child_pid     = 4242;
    r.fault_ns      = SEC(102);
    r.detect_ms     = 612.5;
    r.spawn_ms      = 1.25;
    guard_policy_on_recovery_report(&st, &r, SEC(102) + MS(2));

    /* Driver reports ready 65ms after fault */
    drv_ready_msg_t m;
    memset(&m, 0, sizeof(m));
    m.type      = MSG_DRV_READY;
    m.child_pid = 4242;
    m.ready_ns  = SEC(102) + MS(65);
    guard_policy_on_drv_ready(&st, &m, SEC(102) + MS(65));

    /* Next valid CAN frame arrives 110ms after fault */
    guard_policy_process_frame(&st, &parked, SEC(102) + MS(110), &rep);

    assert(st.drv_restart_count == 1u);
    assert(st.drv_hang_count == 1u);
    assert(fabs(st.last_detect_ms - 612.5) < 0.01);
    assert(fabs(st.last_spawn_ms - 1.25) < 0.01);
    assert(fabs(st.last_ready_ms - 65.0) < 0.01);
    assert(fabs(st.last_e2e_rx_ms - 110.0) < 0.01);
    assert(st.total_frames == frames_before + 1u); /* State preserved */
    printf("[PASS] test_three_stage_self_healing_and_state_retention\n");
}

int main(void) {
    test_slcan_codec();
    test_external_response_spoof_and_unknown_id();
    test_telemetry_stale_and_speed_spoof();
    test_speed_acceleration_normalization();
    test_uwb_and_door_arbitration_lifecycle();
    test_per_id_rate_limit_and_auto_clear();
    test_three_stage_self_healing_and_state_retention();
    printf("\nAll QNX-CAN-Guard v2.0 unit tests PASSED!\n");
    return 0;
}
