#ifndef SLCAN_CODEC_H
#define SLCAN_CODEC_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "can_ipc.h"

static inline int slcan_hex_val(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
    if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
    return -1;
}

/*
 * Parse standard 11-bit SLCAN frame:
 *   t<III><L><DD...>  (e.g. t12381122334455667788)
 * Returns 0 on success, -1 on invalid/ignored line.
 */
static inline int slcan_parse_line(const char *line, can_frame_msg_t *out, uint64_t rx_ns) {
    if (!line || !out) {
        return -1;
    }

    size_t len = strlen(line);
    if (len < 5 || line[0] != 't') {
        return -1;
    }

    int h0  = slcan_hex_val(line[1]);
    int h1  = slcan_hex_val(line[2]);
    int h2  = slcan_hex_val(line[3]);
    int dlc = slcan_hex_val(line[4]);
    if (h0 < 0 || h1 < 0 || h2 < 0 || dlc < 0 || dlc > 8) {
        return -1;
    }

    if (len < (size_t)(5 + dlc * 2)) {
        return -1;
    }

    memset(out, 0, sizeof(*out));
    out->type   = MSG_CAN_FRAME;
    out->can_id = (uint32_t)((h0 << 8) | (h1 << 4) | h2);
    out->dlc    = (uint8_t)dlc;

    for (int i = 0; i < dlc; i++) {
        int hi = slcan_hex_val(line[5 + i * 2]);
        int lo = slcan_hex_val(line[5 + i * 2 + 1]);
        if (hi < 0 || lo < 0) {
            return -1;
        }
        out->data[i] = (uint8_t)((hi << 4) | lo);
    }

    out->rx_ns = rx_ns;
    return 0;
}

/*
 * Format standard 11-bit SLCAN TX frame:
 *   t<III><L><DD...>\r
 * Returns length written (excluding NUL), or -1 on error.
 */
static inline int slcan_format_frame(uint32_t can_id, uint8_t dlc, const uint8_t *data,
                                     char *out, size_t cap) {
    if (!out || can_id > 0x7FFu || dlc > 8u) {
        return -1;
    }
    size_t needed = (size_t)(5 + dlc * 2 + 1 + 1); /* t + III + L + data + \r + \0 */
    if (cap < needed) {
        return -1;
    }

    static const char hex[] = "0123456789ABCDEF";
    size_t pos = 0;
    out[pos++] = 't';
    out[pos++] = hex[(can_id >> 8) & 0x0Fu];
    out[pos++] = hex[(can_id >> 4) & 0x0Fu];
    out[pos++] = hex[can_id & 0x0Fu];
    out[pos++] = hex[dlc & 0x0Fu];
    for (uint8_t i = 0; i < dlc; i++) {
        uint8_t b = data ? data[i] : 0u;
        out[pos++] = hex[(b >> 4) & 0x0Fu];
        out[pos++] = hex[b & 0x0Fu];
    }
    out[pos++] = '\r';
    out[pos]   = '\0';
    return (int)pos;
}

#endif /* SLCAN_CODEC_H */
