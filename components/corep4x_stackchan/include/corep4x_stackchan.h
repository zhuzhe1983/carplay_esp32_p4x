// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "esp_err.h"
#include "stackchan_motion.h"
#ifdef __cplusplus
extern "C" {
#endif
typedef enum { SC_TEST_OFF, SC_TEST_BUSY, SC_TEST_READY, SC_TEST_USB, SC_TEST_FAULT } sc_test_state;
typedef struct {
    int raw; esp_err_t error;
    uint8_t reg, count, flags, attempts, bytes[16];
    int tx_edges, rx_edges;
    int rx_after_tx;
    unsigned frame_errors, fifo_errors;
    uint32_t baud;
} sc_link_diagnostic;
typedef struct {
    uint32_t version;
    int battery_mv[2], shunt_ua[2];
    esp_err_t battery_error[2], power_error, off_error;
    uint8_t vm_out, vm_in;
    sc_link_diagnostic link[2];
    unsigned search_count, search_queries;
    struct { unsigned id, baud; } found[8];
} stackchan_diagnostic;
typedef struct {
    bool body, servos, touch, motor_test_enabled, motor_test_only;
    bool motion_usb_blocked; /* Compatibility field, always false: USB is allowed. */
    bool calibration_released;
    int pitch_zero,pitch_direction;
    sc_mode mode; sc_limits limits; int yaw, pitch; esp_err_t last_error;
    sc_test_state test_state;
    int test_raw[2];
    esp_err_t test_error[2];
} stackchan_status;
esp_err_t stackchan_init(void);
esp_err_t stackchan_set_mode(sc_mode mode);
/* Solid RGB test uses the saved brightness and never enables motor power. */
esp_err_t stackchan_set_rgb(uint8_t red, uint8_t green, uint8_t blue);
esp_err_t stackchan_cycle(int direction);
esp_err_t stackchan_manual(int yaw, int pitch);
/* Asynchronous, explicit offline diagnostics. axis 0=yaw, 1=pitch; direction +/-1.
 * Detection never enables torque. Each jog moves only one ID, then removes VM. */
esp_err_t stackchan_test_detect(void);
esp_err_t stackchan_test_jog(unsigned axis, int direction);
/* Rear USB-C may remain connected. Release torque, then capture the pitch
 * physically aligned by the user as the software Center position. */
esp_err_t stackchan_calibration_release(void);
esp_err_t stackchan_calibration_read(void);
esp_err_t stackchan_calibration_capture(int direction);
/* Worker-owned UART pad loopback; VM is verified OFF throughout. */
esp_err_t stackchan_uart_check(void);
esp_err_t stackchan_set_limits(const sc_limits *limits);
void stackchan_get_status(stackchan_status *status);
/* Last offline run, retained through a reconnect/reset. Reading never powers VM. */
void stackchan_get_diagnostic(stackchan_diagnostic *diagnostic);
#ifdef __cplusplus
}
#endif
