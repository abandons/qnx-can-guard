#ifndef CAN_IPC_H
#define CAN_IPC_H

#include <stdint.h>

#ifdef __QNX__
#include <sys/iomsg.h>
#else
#ifndef _IO_MAX
#define _IO_MAX 0x1FF
#endif
#endif

#define GUARD_DEV_PATH "/dev/can_guard"

/* Custom QNX IPC message types routed through /dev/can_guard */
typedef enum {
    MSG_CAN_FRAME       = _IO_MAX + 1,
    MSG_RECOVERY_REPORT = _IO_MAX + 2,
    MSG_DRV_READY       = _IO_MAX + 3
} guard_msg_type_t;

typedef enum {
    FAULT_NONE  = 0,
    FAULT_CRASH = 1,
    FAULT_HANG  = 2
} guard_fault_type_t;

typedef struct {
    uint16_t type;        /* MSG_CAN_FRAME */
    uint16_t reserved;
    uint32_t can_id;
    uint8_t  dlc;
    uint8_t  data[8];
    uint8_t  pad[3];
    uint64_t rx_ns;       /* CLOCK_MONOTONIC timestamp */
} can_frame_msg_t;

typedef struct {
    uint16_t type;        /* MSG_RECOVERY_REPORT */
    uint16_t fault_type;  /* guard_fault_type_t */
    uint32_t restart_count;
    uint32_t child_pid;
    uint32_t reserved;
    uint64_t fault_ns;    /* CLOCK_MONOTONIC when crash/hang detected */
    double   detect_ms;   /* Hang detection time (0 for crash) */
    double   spawn_ms;    /* Fault detection -> posix_spawn() return (ms) */
} recovery_report_msg_t;

typedef struct {
    uint16_t type;        /* MSG_DRV_READY */
    uint16_t reserved;
    uint32_t child_pid;
    uint64_t ready_ns;    /* CLOCK_MONOTONIC when serial port is initialized */
} drv_ready_msg_t;

typedef struct {
    int32_t  status;        /* 0 = OK, >0 = guard_alert_t */
    uint32_t total_frames;
    uint32_t alert_count;
    uint8_t  has_tx_frame;  /* 1 = transmit tx_can_id/tx_dlc/tx_data on CAN */
    uint8_t  tx_dlc;
    uint8_t  pad[2];
    uint32_t tx_can_id;     /* 0x400 or 0x410 */
    uint8_t  tx_data[8];
} guard_reply_t;

/* Vehicle CAN IDs (11-bit standard, 500 kbps, v2.0 protocol) */
#define CAN_ID_SPEED_GEAR  0x100u
#define CAN_ID_RPM_BRAKE   0x101u
#define CAN_ID_DOOR_CMD    0x200u
#define CAN_ID_UWB_AUTH    0x210u
#define CAN_ID_DOOR_RSP    0x400u
#define CAN_ID_UWB_RSP     0x410u
#define CAN_ID_GUARD_NTF   0x600u

/* Door command sub-commands (0x200 B1) */
#define DOOR_CMD_LOCK      0x00u
#define DOOR_CMD_UNLOCK    0x01u

/* UWB response sub-command echo (0x410 B1) */
#define UWB_RSP_SUBCMD     0x10u

/* Optional UWB zone hint in 0x210 B5 (0x00 = default driver side) */
#define UWB_ZONE_DRIVER    0x00u
#define UWB_ZONE_TRUNK     0x01u
#define UWB_ZONE_APPROACH  0x02u

/* Arbitration decisions (0x400 / 0x410 B2) */
#define DECISION_DENY      0x00u
#define DECISION_ALLOW     0x01u

/* Gear definitions */
#define GEAR_P 0u
#define GEAR_R 1u
#define GEAR_N 2u
#define GEAR_D 3u

/* Shared arbitration reason codes (0x400 and 0x410 B3) */
typedef enum {
    REASON_OK                     = 0x00,
    REASON_ERR_FORMAT             = 0x01,
    REASON_DUP_SEQ                = 0x02,
    REASON_TELEMETRY_STALE        = 0x03,
    REASON_UNSAFE_VEHICLE_STATE   = 0x04,
    REASON_AUTH_MISSING_OR_EXPIRED = 0x05,
    REASON_UWB_DIST_EXCEEDED      = 0x06,
    REASON_UWB_RSSI_MISMATCH      = 0x07,
    REASON_UWB_AUTH_FLAG_INVALID  = 0x08,
    REASON_RATE_LIMITED           = 0x09
} guard_reason_t;

/* Safety rule alert flags */
typedef enum {
    ALERT_NONE               = 0,
    ALERT_UNKNOWN_ID         = 1,
    ALERT_UNSAFE_DOOR_UNLOCK = 2,
    ALERT_SPEED_SPOOF        = 3,
    ALERT_FLOOD_DOS          = 4,
    ALERT_POLICY_DENY        = 5
} guard_alert_t;

/* 0x600 (CAN_ID_GUARD_NTF) B3 sub-reason codes */
typedef enum {
    NTF_REASON_UNKNOWN_ID     = 0x00,
    NTF_REASON_RESPONSE_SPOOF = 0x01,
    NTF_REASON_SPEED_JUMP     = 0x02,
    NTF_REASON_INVALID_FORMAT = 0x03,
    NTF_REASON_FLOOD          = 0x04
} guard_ntf_reason_t;

#endif /* CAN_IPC_H */
