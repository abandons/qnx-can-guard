#ifndef CAN_IPC_H
#define CAN_IPC_H

#include <stdint.h>
#include <sys/iomsg.h>

#define GUARD_DEV_PATH "/dev/can_guard"

/* Custom QNX IPC message types routed through /dev/can_guard */
typedef enum {
    MSG_CAN_FRAME       = _IO_MAX + 1,
    MSG_RECOVERY_REPORT = _IO_MAX + 2
} guard_msg_type_t;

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
    uint16_t reserved;
    uint32_t restart_count;
    uint32_t child_pid;
    double   recovery_ms; /* Crash detection -> respawn ready latency (ms) */
} recovery_report_msg_t;

typedef struct {
    int32_t  status;      /* 0 = OK, >0 = alert code */
    uint32_t total_frames;
    uint32_t alert_count;
} guard_reply_t;

/* Vehicle CAN IDs (500 kbps) */
#define CAN_ID_SPEED_GEAR  0x100u
#define CAN_ID_RPM_BRAKE   0x101u
#define CAN_ID_DOOR_CMD    0x200u

/* Gear definitions */
#define GEAR_P 0u
#define GEAR_R 1u
#define GEAR_N 2u
#define GEAR_D 3u

/* Safety rule alert flags */
typedef enum {
    ALERT_NONE               = 0,
    ALERT_UNKNOWN_ID         = 1,
    ALERT_UNSAFE_DOOR_UNLOCK = 2,
    ALERT_SPEED_SPOOF        = 3,
    ALERT_FLOOD_DOS          = 4
} guard_alert_t;

#endif /* CAN_IPC_H */
