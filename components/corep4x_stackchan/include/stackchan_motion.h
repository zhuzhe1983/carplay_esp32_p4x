// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum { SC_STOP, SC_IDLE, SC_DANCE, SC_NIGHT, SC_ALERT, SC_MANUAL, SC_RGB, SC_MODE_COUNT } sc_mode;
typedef struct { int yaw_limit; int pitch_min, pitch_max; unsigned brightness; } sc_limits;
typedef struct {
    sc_mode mode;
    sc_limits limits;
    int yaw, pitch, target_yaw, target_pitch; /* tenths of a degree */
    int anchor_yaw, anchor_pitch; /* measured pose at mode entry, within limits */
    uint32_t elapsed, next_look;
    uint8_t rgb[12][3];
    uint8_t solid_rgb[3];
    bool motors;
} sc_motion;
typedef struct {
    uint32_t first[3], last_touch, released_at;
    unsigned seen;
    bool latched, held;
} sc_gesture;

bool sc_limits_valid(const sc_limits *limits);
/* Factory home is pitch zero; use its nearest allowed angle for Center. */
int sc_neutral_pitch(const sc_limits *limits);
/* Derive a software reference so Center maps exactly to the measured raw pose. */
bool sc_pitch_center_zero(const sc_limits *limits,int center,int direction,int low,int high,int *zero);
void sc_motion_init(sc_motion *motion, const sc_limits *limits, int yaw, int pitch);
bool sc_motion_mode(sc_motion *motion, sc_mode mode);
bool sc_motion_manual(sc_motion *motion, int yaw, int pitch);
void sc_motion_rgb(sc_motion *motion, uint8_t red, uint8_t green, uint8_t blue);
void sc_motion_tick(sc_motion *motion, unsigned dt_ms, uint32_t random);
const char *sc_mode_name(sc_mode mode);
bool sc_mode_parse(const char *text, sc_mode *mode);
sc_mode sc_mode_cycle(sc_mode mode, int direction);
/* zones: bit0 front, bit1 middle, bit2 back. +1 next, -1 previous, 2 long-press stop. */
int sc_gesture_update(sc_gesture *gesture, unsigned zones, uint32_t now_ms);
size_t sc_servo_packet(uint8_t *out, size_t capacity, uint8_t id, uint8_t instruction, const uint8_t *params, size_t count);
/* Validate complete status packets, including length, ID, error and checksum. */
bool sc_servo_status(const uint8_t *packet, size_t length, uint8_t id, size_t payload);
/* Scan an RX stream for a checksummed reply, skipping request echoes/noise.
 * Servo fault bits are returned separately; a fault reply is still a packet. */
bool sc_servo_reply(const uint8_t *stream, size_t length, uint8_t id, uint8_t reg,
                    size_t payload, uint8_t *out, uint8_t *fault);
int sc_yaw_raw(int angle, int zero);
int sc_pitch_raw(int angle, int zero);
/* A test press is six raw units (1.875 degrees), within five degrees of the
 * detected pose. Reject invalid feedback/bounds; never clamp to another pose. */
bool sc_test_jog_target(int current, int anchor, int direction, int low, int high, int *target);
