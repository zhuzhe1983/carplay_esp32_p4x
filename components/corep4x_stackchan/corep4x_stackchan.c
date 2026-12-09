// SPDX-License-Identifier: GPL-3.0-or-later
#include "corep4x_stackchan.h"
#include "bsp/board.h"
#include "driver/uart.h"
#include "driver/gpio.h"
#include "driver/pulse_cnt.h"
#include "soc/uart_struct.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "nvs.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include <string.h>
#include <stdio.h>

#define SERVO_UART UART_NUM_1
static const char *TAG = "STACKCHAN";
static i2c_master_dev_handle_t body, top;
static SemaphoreHandle_t lock;
static TaskHandle_t worker_task;
static stackchan_status status;
static sc_mode desired;
static int manual_yaw, manual_pitch;
static unsigned generation;
static uint8_t desired_rgb[3];
static bool servo_uart_ready;
static bool servo_bus_connected;
static int pitch_zero=CONFIG_STACKCHAN_PITCH_ZERO;
static int pitch_direction=1;
typedef struct { uint32_t version;int zero,direction; } pitch_calibration;
static bool calibration_released;
static stackchan_diagnostic diagnostic;
/* Written only by the motor worker, copied to public diagnostics after VM off. */
static sc_link_diagnostic serial_diagnostic[2];
static i2c_master_dev_handle_t battery_monitor;
static pcnt_unit_handle_t line_counter[2];
static QueueHandle_t uart_events;
enum { TEST_NONE, TEST_DETECT, TEST_JOG, TEST_UARTCHECK, TEST_CAL_RELEASE, TEST_CAL_READ, TEST_CAL_CAPTURE };
static unsigned test_job, test_axis, test_generation;
static int test_direction;
static bool test_running;
static unsigned active_test_sequence;
static bool test_current(unsigned sequence);
static int pitch_angle(int raw) { return (raw-pitch_zero)*50/16*pitch_direction; }
static int pitch_target(int angle) { return sc_pitch_raw(angle*pitch_direction,pitch_zero); }

static esp_err_t read_reg(i2c_master_dev_handle_t dev, uint8_t reg, uint8_t *out, size_t n)
{ return i2c_master_transmit_receive(dev, &reg, 1, out, n, 50); }
static esp_err_t write_reg(i2c_master_dev_handle_t dev, uint8_t reg, uint8_t value)
{ const uint8_t bytes[] = {reg, value}; return i2c_master_transmit(dev, bytes, sizeof(bytes), 50); }
static esp_err_t body_bit(uint8_t reg, unsigned pin, bool value)
{
    uint8_t old;
    reg += pin / 8;
    ESP_RETURN_ON_ERROR(read_reg(body, reg, &old, 1), TAG, "read body IOE");
    return write_reg(body, reg, value ? old | (1u << (pin % 8)) : old & ~(1u << (pin % 8)));
}
static esp_err_t servo_bus_park(void)
{
#if CONFIG_STACKCHAN_MOTORS_ENABLED
    /* A live UART TX idles HIGH. Disconnect it before removing VM so the
     * unpowered servo bus is not driven through the signal converter. Keep
     * the controller allocated, but neither pad driven until VM has settled. */
    servo_bus_connected = false;
    esp_err_t e = gpio_reset_pin(GPIO_NUM_39);
    const esp_err_t rx = gpio_reset_pin(GPIO_NUM_12);
    if (e == ESP_OK) e = rx;
    const gpio_config_t pins = {.pin_bit_mask=(1ULL << 39) | (1ULL << 12),
        .mode=GPIO_MODE_INPUT,.pull_up_en=GPIO_PULLUP_DISABLE,
        .pull_down_en=GPIO_PULLDOWN_DISABLE,.intr_type=GPIO_INTR_DISABLE};
    const esp_err_t floating = gpio_config(&pins);
    if (e == ESP_OK) e = floating;
    return e;
#else
    return ESP_OK;
#endif
}
static esp_err_t servo_bus_connect(void)
{
    if (!servo_uart_ready) return ESP_ERR_INVALID_STATE;
    /* Explicitly select GPIO for LPG12 as well as connecting the UART matrix. */
    const gpio_config_t rx = {.pin_bit_mask=1ULL << 12,.mode=GPIO_MODE_INPUT,
        .pull_up_en=GPIO_PULLUP_ENABLE,.pull_down_en=GPIO_PULLDOWN_DISABLE,.intr_type=GPIO_INTR_DISABLE};
    ESP_RETURN_ON_ERROR(gpio_config(&rx), TAG, "servo RX GPIO");
    ESP_RETURN_ON_ERROR(uart_set_pin(SERVO_UART, GPIO_NUM_39, GPIO_NUM_12,
        UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE), TAG, "M5-Bus servo TX39/RX12");
    uart_flush_input(SERVO_UART);
    servo_bus_connected = true;
    return ESP_OK;
}
static esp_err_t power(bool on)
{
    /* Still attempt VM OFF even if releasing a pad failed. */
    const esp_err_t parked = on ? ESP_OK : servo_bus_park();
    ESP_RETURN_ON_ERROR(body_bit(0x05, 0, on), TAG, "VM output");
    uint8_t actual;
    ESP_RETURN_ON_ERROR(read_reg(body, 0x05, &actual, 1), TAG, "VM readback");
    return !!(actual & 1) == on ? parked : ESP_ERR_INVALID_RESPONSE;
}
static esp_err_t rgb_supply_enable(i2c_master_bus_handle_t bus)
{
    /* The touch board's WS2812 supply is BUS_5V, independent of servo VM.
     * CoreP4X drives that rail with PM1 BOOST_EN; its state is not retained
     * through every reset. Preserve charging and all other power bits. */
    const i2c_device_config_t cfg={.dev_addr_length=I2C_ADDR_BIT_LEN_7,.device_address=0x6e,.scl_speed_hz=100000};
    i2c_master_dev_handle_t pm1=NULL;
    ESP_RETURN_ON_ERROR(i2c_master_bus_add_device(bus,&cfg,&pm1),TAG,"attach RGB supply PM1");
    uint8_t previous=0,actual=0;
    esp_err_t e=read_reg(pm1,0x06,&previous,1);
    if(e==ESP_OK && !(previous&8)) e=write_reg(pm1,0x06,previous|8);
    if(e==ESP_OK) { vTaskDelay(pdMS_TO_TICKS(50));e=read_reg(pm1,0x06,&actual,1); }
    if(e==ESP_OK && !(actual&8)) e=ESP_ERR_INVALID_RESPONSE;
    if(e==ESP_OK) ESP_LOGI(TAG,"RGB BUS_5V enabled: PM1 power=%02x->%02x; servo VM remains off",previous,actual);
    i2c_master_bus_rm_device(pm1);
    return e;
}
static esp_err_t leds(const uint8_t rgb[12][3])
{
    uint8_t data[25] = {0x30};
    for (unsigned i = 0; i < 12; ++i) {
        uint16_t color = ((rgb[i][0] & 0xf8) << 8) | ((rgb[i][1] & 0xfc) << 3) | (rgb[i][2] >> 3);
        data[1 + i*2] = color; data[2 + i*2] = color >> 8;
    }
    ESP_RETURN_ON_ERROR(i2c_master_transmit(body, data, sizeof(data), 50), TAG, "write RGB");
    return write_reg(body, 0x24, 12 | 0x40);
}
static esp_err_t servo_send(uint8_t id, uint8_t command, const uint8_t *params, size_t count)
{
    if (!servo_uart_ready || !servo_bus_connected) return ESP_ERR_INVALID_STATE;
    uint8_t bytes[32];
    const size_t n = sc_servo_packet(bytes, sizeof(bytes), id, command, params, count);
    if (!n) return ESP_ERR_INVALID_SIZE;
    uart_flush_input(SERVO_UART);
    if (uart_write_bytes(SERVO_UART, bytes, n) != (int)n) return ESP_FAIL;
    return uart_wait_tx_done(SERVO_UART, pdMS_TO_TICKS(20));
}
static esp_err_t line_counter_init(unsigned index, int pin)
{
    const pcnt_unit_config_t cfg = {.low_limit=-1,.high_limit=30000};
    ESP_RETURN_ON_ERROR(pcnt_new_unit(&cfg, &line_counter[index]), TAG, "line counter unit");
    pcnt_channel_handle_t channel;
    /* PCNT enables the pad input without replacing UART's GPIO matrix output.
     * Hardware counts both edges with no per-bit interrupts or UART decoding. */
    const pcnt_chan_config_t input = {.edge_gpio_num=pin,.level_gpio_num=-1};
    ESP_RETURN_ON_ERROR(pcnt_new_channel(line_counter[index], &input, &channel), TAG, "line counter channel");
    ESP_RETURN_ON_ERROR(pcnt_channel_set_edge_action(channel, PCNT_CHANNEL_EDGE_ACTION_INCREASE, PCNT_CHANNEL_EDGE_ACTION_INCREASE), TAG, "line counter edges");
    ESP_RETURN_ON_ERROR(pcnt_unit_enable(line_counter[index]), TAG, "line counter enable");
    return pcnt_unit_start(line_counter[index]);
}
static void line_clear(void)
{
    for (unsigned i=0;i<2;++i) if (line_counter[i]) (void)pcnt_unit_clear_count(line_counter[i]);
    if (uart_events) xQueueReset(uart_events);
}
static void line_capture(sc_link_diagnostic *d)
{
    d->tx_edges=d->rx_edges=-1;
    if (line_counter[0]) (void)pcnt_unit_get_count(line_counter[0], &d->tx_edges);
    if (line_counter[1]) (void)pcnt_unit_get_count(line_counter[1], &d->rx_edges);
    (void)uart_get_baudrate(SERVO_UART, &d->baud);
    uart_event_t event;
    while (uart_events && xQueueReceive(uart_events, &event, 0) == pdTRUE) {
        if (event.type == UART_FRAME_ERR || event.type == UART_PARITY_ERR || event.type == UART_BREAK) ++d->frame_errors;
        else if (event.type == UART_FIFO_OVF || event.type == UART_BUFFER_FULL) ++d->fifo_errors;
    }
}
static esp_err_t servo_read(uint8_t id, uint8_t reg, uint8_t *out, size_t n)
{
    if (n > 10 || id < 1 || id > 2) return ESP_ERR_INVALID_SIZE;
    const uint8_t params[] = {reg, (uint8_t)n};
    sc_link_diagnostic *d = &serial_diagnostic[id - 1];
    memset(d, 0, sizeof(*d)); d->raw = -1; d->reg = reg;
    for (unsigned attempt = 1; attempt <= 3; ++attempt) {
        d->attempts = attempt;
        if (test_running && !test_current(active_test_sequence)) { d->error = ESP_ERR_INVALID_STATE; return d->error; }
        line_clear();
        esp_err_t e = servo_send(id, 2, params, sizeof(params));
        if (e != ESP_OK) { line_capture(d); d->error = e; return e; }
        int rx_before=0;
        if (line_counter[1]) (void)pcnt_unit_get_count(line_counter[1], &rx_before);
        uint8_t bytes[64], flags = 0; size_t used = 0;
        const int64_t deadline = esp_timer_get_time() + 50000;
        while (used < sizeof(bytes) && esp_timer_get_time() < deadline) {
            if (test_running && !test_current(active_test_sequence)) { line_capture(d); d->error = ESP_ERR_INVALID_STATE; return d->error; }
            int got = uart_read_bytes(SERVO_UART, bytes + used, sizeof(bytes) - used, pdMS_TO_TICKS(2));
            if (got > 0) used += got;
            if (sc_servo_reply(bytes, used, id, reg, n, out, &flags)) {
                d->count = used; d->flags = flags;
                memcpy(d->bytes, bytes, used < sizeof(d->bytes) ? used : sizeof(d->bytes));
                d->error = flags ? ESP_ERR_INVALID_STATE : ESP_OK;
                line_capture(d);
                d->rx_after_tx=d->rx_edges-rx_before;
                return d->error;
            }
        }
        d->count = used;
        line_capture(d);
        d->rx_after_tx=d->rx_edges-rx_before;
        memcpy(d->bytes, bytes, used < sizeof(d->bytes) ? used : sizeof(d->bytes));
        d->error = used ? ESP_ERR_INVALID_RESPONSE : ESP_ERR_TIMEOUT;
        if (attempt < 3) vTaskDelay(pdMS_TO_TICKS(10));
    }
    ESP_LOGW(TAG, "servo ID%u reg%u: %s, RX=%u bytes, attempts=%u", id, reg, esp_err_to_name(d->error), d->count, d->attempts);
    if (d->count) ESP_LOG_BUFFER_HEX_LEVEL(TAG, d->bytes, d->count < 16 ? d->count : 16, ESP_LOG_WARN);
    return d->error;
}
static void uart_check(unsigned sequence)
{
    /* Runs in the sole UART worker, separate from offline motor detection.
     * Route RX temporarily to the actual TX pad, not an internal UART loop.
     * The pattern contains no SCS header and VM is never switched on. */
    esp_err_t e = power(false);
    uint8_t output = 1;
    if (e == ESP_OK) e = read_reg(body, 0x05, &output, 1);
    if (e == ESP_OK && (output & 1)) e = ESP_ERR_INVALID_STATE;
    ESP_LOGI(TAG,"UART_IDLE tx39=%d rx12=%d tx_inv=%u rx_inv=%u loopback=%u irda=%u rs485=%u conf0=%08lx",
        gpio_get_level(39),gpio_get_level(12),(unsigned)UART1.conf0_sync.txd_inv,(unsigned)UART1.conf0_sync.rxd_inv,
        (unsigned)UART1.conf0_sync.loopback,(unsigned)UART1.conf0_sync.irda_en,(unsigned)UART1.rs485_conf_sync.rs485_en,
        (unsigned long)UART1.conf0_sync.val);
    static const uint8_t regs[]={0x03,0x05,0x07,0x09,0x0b,0x13,0x15,0x1b,0x23};
    for (unsigned i=0;i<sizeof(regs);++i) {
        uint8_t value[2]={0}; const esp_err_t r=read_reg(body,regs[i],value,sizeof(value));
        ESP_LOGI(TAG,"BODY_REG addr=%02x value=%02x%02x result=%s",regs[i],value[1],value[0],esp_err_to_name(r));
    }
    const uint8_t pattern[] = {0x55,0x33,0xcc,0xaa,0x00,0xff,0x81,0x7e};
    uint8_t received[sizeof(pattern)] = {0}; int got=0;
    sc_link_diagnostic counters={0};
    if (e == ESP_OK) e = uart_set_pin(SERVO_UART, 39, 39, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
    if (e == ESP_OK) {
        line_clear(); uart_flush_input(SERVO_UART);
        if (uart_write_bytes(SERVO_UART, pattern, sizeof(pattern)) != sizeof(pattern)) e=ESP_FAIL;
        if (e == ESP_OK) e=uart_wait_tx_done(SERVO_UART, pdMS_TO_TICKS(20));
        if (e == ESP_OK) got=uart_read_bytes(SERVO_UART, received, sizeof(received), pdMS_TO_TICKS(30));
        line_capture(&counters);
        if (e == ESP_OK && (got != sizeof(pattern) || memcmp(pattern, received, sizeof(pattern)))) e=ESP_ERR_INVALID_RESPONSE;
    }
    const esp_err_t restored=servo_bus_park();
    if (e == ESP_OK) e=restored;
    uart_flush_input(SERVO_UART);
    ESP_LOGI(TAG,"UART_PAD_CHECK result=%s sent=8 received=%d match=%d tx_edges=%d rx12_edges=%d baud=%lu parked=%s VM=off",
        esp_err_to_name(e),got,got==sizeof(pattern) && !memcmp(pattern,received,sizeof(pattern)), counters.tx_edges,counters.rx_edges,
        (unsigned long)counters.baud,esp_err_to_name(restored));
    if (got > 0) ESP_LOG_BUFFER_HEX_LEVEL(TAG,received,got,ESP_LOG_INFO);
    xSemaphoreTake(lock, portMAX_DELAY);
    if (test_generation == sequence) { status.test_state=SC_TEST_OFF;status.last_error=e; }
    xSemaphoreGive(lock);
}
static esp_err_t position(int *yaw, int *pitch)
{
    uint8_t raw[2];
    ESP_RETURN_ON_ERROR(servo_read(1, 56, raw, 2), TAG, "yaw feedback");
    const unsigned y = ((unsigned)raw[0] << 8) | raw[1];
    ESP_RETURN_ON_ERROR(servo_read(2, 56, raw, 2), TAG, "pitch feedback");
    const unsigned p = ((unsigned)raw[0] << 8) | raw[1];
    if (y > 1000 || p > 1000) return ESP_ERR_INVALID_RESPONSE;
    *yaw = ((int)y - CONFIG_STACKCHAN_YAW_ZERO) * 50 / 16;
    *pitch = pitch_angle(p);
    return ESP_OK;
}
static esp_err_t torque(bool on)
{
    const uint8_t params[] = {40, on};
    return servo_send(0xfe, 3, params, sizeof(params));
}
static bool test_current(unsigned sequence)
{
    xSemaphoreTake(lock, portMAX_DELAY);
    const bool current = test_generation == sequence;
    xSemaphoreGive(lock);
    return current;
}
static esp_err_t test_wait(unsigned sequence, unsigned ms)
{
    for (unsigned elapsed = 0; elapsed < ms; elapsed += 20) {
        if (!test_current(sequence)) return ESP_ERR_INVALID_STATE;
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    return test_current(sequence) ? ESP_OK : ESP_ERR_INVALID_STATE;
}
static esp_err_t test_power_up(unsigned sequence)
{
    if (!test_current(sequence)) return ESP_ERR_INVALID_STATE;
    ESP_RETURN_ON_ERROR(power(false), TAG, "test VM off / bus parked");
    ESP_RETURN_ON_ERROR(test_wait(sequence, 250), TAG, "test cancelled during power off");
    ESP_RETURN_ON_ERROR(power(true), TAG, "test VM");
    /* The working official 1.6.2 boot first opens UART about 780ms after VM
     * ON (IOE/RGB waits plus IMU init). Keep a full second electrically quiet;
     * do not send repeated torque commands into the servo's power-up window. */
    ESP_RETURN_ON_ERROR(test_wait(sequence, 1000), TAG, "test cancelled during supply startup");
    ESP_RETURN_ON_ERROR(servo_bus_connect(), TAG, "test servo bus after supply startup");
    ESP_LOGI(TAG,"Motor test: VM settled 1000ms; TX39/RX12 now connected, no startup UART traffic");
    return ESP_OK;
}
static esp_err_t test_read_axis(unsigned axis, int *raw, int *low, int *high)
{
    uint8_t pose[2], bounds[4];
    ESP_RETURN_ON_ERROR(servo_read(axis + 1, 56, pose, sizeof(pose)), TAG, "test position");
    *raw = (pose[0] << 8) | pose[1];
    ESP_RETURN_ON_ERROR(servo_read(axis + 1, 9, bounds, sizeof(bounds)), TAG, "test position mode");
    *low = (bounds[0] << 8) | bounds[1]; *high = (bounds[2] << 8) | bounds[3];
    /* Both zero means PWM/wheel mode on SCS0009. Never change its EEPROM. */
    if (*low >= *high || *high > 1023 || *raw > 1000 || *raw < *low || *raw > *high) return ESP_ERR_INVALID_RESPONSE;
    /* Intersect a factory 0..1023 EEPROM span with StackChan's 0..1000 range. */
    if (*high > 1000) *high = 1000;
    return ESP_OK;
}
static esp_err_t test_goal(unsigned axis, int raw)
{
    const uint8_t p[] = {42, raw >> 8, raw, 1, 144, 0, 0}; /* 400ms, speed=0 */
    ESP_RETURN_ON_ERROR(servo_send(axis + 1, 3, p, sizeof(p)), TAG, "test goal");
    /* A servo configured to acknowledge writes can reply after TX completes.
     * Let that ACK arrive before servo_read flushes RX for its own response. */
    vTaskDelay(pdMS_TO_TICKS(3));
    uint8_t goal[2];
    ESP_RETURN_ON_ERROR(servo_read(axis + 1, 42, goal, sizeof(goal)), TAG, "test goal readback");
    return (((int)goal[0] << 8) | goal[1]) == raw ? ESP_OK : ESP_ERR_INVALID_RESPONSE;
}
static void battery_sample(stackchan_diagnostic *d, unsigned sample)
{
    uint8_t voltage[2], shunt[2];
    esp_err_t e = battery_monitor ? read_reg(battery_monitor, 2, voltage, sizeof(voltage)) : ESP_ERR_NOT_FOUND;
    if (e == ESP_OK) e = read_reg(battery_monitor, 1, shunt, sizeof(shunt));
    d->battery_error[sample] = e;
    if (e == ESP_OK) {
        d->battery_mv[sample] = (((unsigned)voltage[0] << 8) | voltage[1]) * 5 / 4;
        /* INA226 shunt LSB=2.5uV, Body shunt=10mOhm: 250uA/count. */
        d->shunt_ua[sample] = (int16_t)((shunt[0] << 8) | shunt[1]) * 250;
    }
}
static void diagnostic_save(const stackchan_diagnostic *d)
{
    nvs_handle_t n;
    esp_err_t e = nvs_open("stackchan", NVS_READWRITE, &n);
    if (e != ESP_OK) { ESP_LOGW(TAG, "diagnostic save: %s", esp_err_to_name(e)); return; }
    e = nvs_set_blob(n, "last_test", d, sizeof(*d));
    if (e == ESP_OK) e = nvs_commit(n);
    nvs_close(n);
    if (e != ESP_OK) ESP_LOGW(TAG, "diagnostic save: %s", esp_err_to_name(e));
}
static bool servo_ping(unsigned id, sc_link_diagnostic *result)
{
    memset(result,0,sizeof(*result)); line_clear();
    if (servo_send(id, 1, NULL, 0) != ESP_OK) return false;
    int rx_before=0;
    if (line_counter[1]) (void)pcnt_unit_get_count(line_counter[1], &rx_before);
    uint8_t bytes[64]; size_t used=0; bool found=false;
    const int64_t until=esp_timer_get_time()+40000;
    while (used<sizeof(bytes) && esp_timer_get_time()<until && test_current(active_test_sequence)) {
        int got=uart_read_bytes(SERVO_UART,bytes+used,sizeof(bytes)-used,pdMS_TO_TICKS(2));
        if (got>0) used+=got;
        for (size_t offset=0;offset+6<=used;++offset) {
            if (sc_servo_status(bytes+offset,6,id,0)) { found=true; break; }
        }
        if (found) break;
    }
    line_capture(result); result->count=used; result->rx_after_tx=result->rx_edges-rx_before;
    return found;
}
static void search_note(stackchan_diagnostic *d, unsigned id, unsigned baud)
{
    if (d->search_count<sizeof(d->found)/sizeof(d->found[0])) {
        d->found[d->search_count].id=id; d->found[d->search_count].baud=baud; ++d->search_count;
    }
    ESP_LOGI(TAG,"servo search: PING reply ID%u at %u baud",id,baud);
}
static unsigned servo_search(stackchan_diagnostic *d)
{
    /* PING only: no goal, ID, baud, mode, or EEPROM writes. A healthy PING
     * response must have error=0, so an echoed request (instruction=1) cannot
     * be mistaken for a reply. Change the controller's baud, never the servo. */
    static const unsigned rates[]={1000000,500000,250000,128000,115200,76800,57600,38400};
    unsigned matched=0;
    for (unsigned b=0;b<sizeof(rates)/sizeof(rates[0]) && test_current(active_test_sequence);++b) {
        if (uart_set_baudrate(SERVO_UART,rates[b])!=ESP_OK) continue;
        unsigned ids=0;
        for (unsigned id=1;id<=2 && test_current(active_test_sequence);++id) {
            sc_link_diagnostic line; ++d->search_queries;
            if (servo_ping(id,&line)) { search_note(d,id,rates[b]); ids|=1u<<id; }
        }
        if (ids==6) { matched=rates[b];break; }
    }
    if (!matched && test_current(active_test_sequence)) {
        /* Find a nonstandard ID without assigning an unknown motor to an axis.
         * Limit this extra scan to 0..31 at the first observed/default baud. */
        const unsigned rate=d->search_count?d->found[0].baud:1000000;
        if (uart_set_baudrate(SERVO_UART,rate)==ESP_OK) {
            for (unsigned id=0;id<=31 && test_current(active_test_sequence);++id) {
                if (id==1 || id==2) continue;
                sc_link_diagnostic line; ++d->search_queries;
                if (servo_ping(id,&line)) search_note(d,id,rate);
            }
        }
    }
    (void)uart_set_baudrate(SERVO_UART,matched?matched:1000000);
    ESP_LOGI(TAG,"servo search: queries=%u replies=%u matched_pair_baud=%u",d->search_queries,d->search_count,matched);
    return matched;
}
static void motor_test(unsigned job, unsigned axis, int direction, unsigned sequence, int anchor[2])
{
    stackchan_diagnostic d = {.version = 2};
    test_running = true; active_test_sequence = sequence;
    memset(serial_diagnostic, 0, sizeof(serial_diagnostic));
    int raw[2] = {-1, -1}, low[2] = {0}, high[2] = {0};
    esp_err_t errors[2] = {ESP_OK, ESP_OK};
    battery_sample(&d, 0);
    esp_err_t e = test_power_up(sequence);
    d.power_error = e;
    if (e == ESP_OK) {
        (void)read_reg(body, 0x05, &d.vm_out, 1); (void)read_reg(body, 0x07, &d.vm_in, 1);
        battery_sample(&d, 1);
    } else d.battery_error[1] = ESP_ERR_INVALID_STATE;
    if (e == ESP_OK) {
        /* Read each ID independently so a missing yaw response does not hide
         * the pitch result. No movement is permitted unless both are valid. */
        for (unsigned a = 0; a < 2; ++a) {
            errors[a] = test_current(sequence) ? test_read_axis(a, &raw[a], &low[a], &high[a]) : ESP_ERR_INVALID_STATE;
            if (errors[a] != ESP_OK) e = errors[a];
        }
    } else errors[0] = errors[1] = e;
    if (job==TEST_DETECT && d.power_error==ESP_OK && raw[0]<0 && raw[1]<0 && test_current(sequence)) {
        const unsigned baud=servo_search(&d);
        if (baud && test_current(sequence)) {
            /* Now that both expected IDs answered at this baud, turn torque
             * off there before re-reading positions/mode. No auto-centering. */
            e=torque(false);
            if (e==ESP_OK) e=test_wait(sequence,40);
            if (e==ESP_OK) {
                for (unsigned a=0;a<2;++a) {
                    errors[a]=test_current(sequence)?test_read_axis(a,&raw[a],&low[a],&high[a]):ESP_ERR_INVALID_STATE;
                    if (errors[a]!=ESP_OK) e=errors[a];
                }
            } else errors[0]=errors[1]=e;
        }
    }
    if (e == ESP_OK) {
        /* Read feedback first, as the official Servo::init does, then release
         * torque before permitting any guarded jog goal. */
        e = torque(false);
        if (e == ESP_OK) e = test_wait(sequence, 20);
    }
    if (e == ESP_OK && job == TEST_JOG) {
        int target;
        if (!sc_test_jog_target(raw[axis], anchor[axis], direction, low[axis], high[axis], &target)) e = ESP_ERR_INVALID_ARG;
        /* Seed and verify the measured pose while torque is OFF, so enabling
         * one servo cannot jump to a stale absolute goal. The other stays off. */
        if (e == ESP_OK && test_current(sequence)) e = test_goal(axis, raw[axis]);
        else if (e == ESP_OK) e = ESP_ERR_INVALID_STATE;
        if (e == ESP_OK && test_current(sequence)) {
            const uint8_t on[] = {40, 1};
            e = servo_send(axis + 1, 3, on, sizeof(on));
            vTaskDelay(pdMS_TO_TICKS(3));
        } else if (e == ESP_OK) e = ESP_ERR_INVALID_STATE;
        if (e == ESP_OK && test_current(sequence)) e = test_goal(axis, target);
        else if (e == ESP_OK) e = ESP_ERR_INVALID_STATE;
        /* Feedback and disconnect/cancel checks while moving; no repeats or
         * queued presses. Cut power for unexpected travel or a missing reply. */
        for (unsigned t = 0; e == ESP_OK && t < 10; ++t) {
            e = test_wait(sequence, 40);
            uint8_t pose[2];
            if (e == ESP_OK) e = servo_read(axis + 1, 56, pose, sizeof(pose));
            if (e == ESP_OK) {
                raw[axis] = (pose[0] << 8) | pose[1];
                if (raw[axis] < target - 9 || raw[axis] > target + 9 ||
                    raw[axis] < anchor[axis] - 16 || raw[axis] > anchor[axis] + 16) e = ESP_ERR_INVALID_RESPONSE;
            }
        }
        if (e != ESP_OK) errors[axis] = e;
    }
    (void)torque(false);
    const esp_err_t off = power(false);
    test_running = false;
    d.off_error = off;
    if (e == ESP_OK) e = off;
    memcpy(d.link, serial_diagnostic, sizeof(d.link));
    for (unsigned a = 0; a < 2; ++a) { d.link[a].raw = raw[a]; d.link[a].error = errors[a]; }
    xSemaphoreTake(lock, portMAX_DELAY);
    diagnostic = d;
    if (sequence == test_generation) {
        memcpy(status.test_raw, raw, sizeof(raw)); memcpy(status.test_error, errors, sizeof(errors));
        status.test_state = e == ESP_OK ? SC_TEST_READY : SC_TEST_FAULT;
        status.last_error = e;
        if (e == ESP_OK) {
            if (job == TEST_DETECT) memcpy(anchor, raw, sizeof(raw));
            status.servos = !status.motor_test_only;
            status.yaw = (raw[0] - CONFIG_STACKCHAN_YAW_ZERO) * 5 / 16;
            status.pitch = pitch_angle(raw[1])/10;
        }
        ESP_LOGI(TAG, "offline test job=%u ID1=%d/%s RX%u ID2=%d/%s RX%u result=%s; VM off=%s; Body BAT=%d/%d mV", job,
            raw[0], esp_err_to_name(errors[0]), d.link[0].count, raw[1], esp_err_to_name(errors[1]), d.link[1].count,
            esp_err_to_name(e), esp_err_to_name(off), d.battery_mv[0], d.battery_mv[1]);
    }
    xSemaphoreGive(lock);
    /* Reconnecting USB may reset P4. Keep the failed offline transaction so
     * the next serial session can inspect it without powering either motor. */
    if (job == TEST_DETECT || e != ESP_OK) diagnostic_save(&d);
}
static esp_err_t move(const sc_motion *motion)
{
    const unsigned y = sc_yaw_raw(motion->yaw, CONFIG_STACKCHAN_YAW_ZERO);
    const unsigned p = pitch_target(motion->pitch);
    /* SCS0009 words are big endian. Sync-write addresses both servos atomically. */
    const uint8_t params[] = {42, 6, 1, y >> 8, y, 0, 40, 0, 0, 2, p >> 8, p, 0, 40, 0, 0};
    return servo_send(0xfe, 0x83, params, sizeof(params));
}
static void load_limits(sc_limits *limits)
{
    *limits = (sc_limits){.yaw_limit = 128, .pitch_min = 5, .pitch_max = 85, .brightness = 30};
    nvs_handle_t n;
    if (nvs_open("stackchan", NVS_READONLY, &n) != ESP_OK) return;
    int32_t saved_zero;
    if (nvs_get_i32(n,"pitch_zero",&saved_zero)==ESP_OK && saved_zero>=0 && saved_zero<=1000) pitch_zero=saved_zero;
    pitch_calibration cal;size_t cal_bytes=sizeof(cal);
    if(nvs_get_blob(n,"pitch_cal",&cal,&cal_bytes)==ESP_OK && cal_bytes==sizeof(cal) && cal.version==1 &&
       cal.zero>=0 && cal.zero<=1000 && (cal.direction==1 || cal.direction==-1)) { pitch_zero=cal.zero;pitch_direction=cal.direction; }
    sc_limits saved;
    size_t bytes = sizeof(saved);
    if (nvs_get_blob(n, "limits", &saved, &bytes) == ESP_OK && bytes == sizeof(saved) && sc_limits_valid(&saved)) *limits = saved;
    nvs_close(n);
}
static void set_error(esp_err_t error)
{
    xSemaphoreTake(lock, portMAX_DELAY);
    status.last_error = error; desired = SC_STOP; ++generation;
    ++test_generation; test_job = TEST_NONE; status.test_state = SC_TEST_OFF;
    status.calibration_released=false;
    xSemaphoreGive(lock);
    if (servo_uart_ready) (void)torque(false);
    (void)power(false);
    calibration_released=false;
}
static void calibration_job(unsigned job,unsigned sequence,int direction)
{
    test_running=true;active_test_sequence=sequence;
    int raw[2]={-1,-1},low[2]={0},high[2]={0};
    esp_err_t e=ESP_OK;
    if (job==TEST_CAL_RELEASE) {
        calibration_released=false;
        e=test_power_up(sequence);
        if(e==ESP_OK) e=torque(false);
    } else if (!calibration_released || !servo_bus_connected) e=ESP_ERR_INVALID_STATE;
    for(unsigned a=0;e==ESP_OK && a<2;++a) {
        if(!test_current(sequence)) { e=ESP_ERR_INVALID_STATE;break; }
        uint8_t enabled=1;e=servo_read(a+1,40,&enabled,1);
        if(e==ESP_OK && enabled) e=ESP_ERR_INVALID_RESPONSE;
        if(e==ESP_OK) e=test_read_axis(a,&raw[a],&low[a],&high[a]);
    }
    const bool verified_off=e==ESP_OK;
    int candidate=pitch_zero;
    if(e==ESP_OK && job==TEST_CAL_CAPTURE) {
        sc_limits limits; xSemaphoreTake(lock,portMAX_DELAY);limits=status.limits;xSemaphoreGive(lock);
        if(!sc_pitch_center_zero(&limits,raw[1],direction,low[1],high[1],&candidate)) e=ESP_ERR_INVALID_ARG;
    }
    if(e==ESP_OK && !test_current(sequence)) e=ESP_ERR_INVALID_STATE;
    /* RELEASE and READ leave VM on with both torque registers verified zero.
     * CAPTURE removes VM before persisting the new reference. */
    if(job!=TEST_CAL_CAPTURE && e==ESP_OK && test_current(sequence)) calibration_released=true;
    else {
        (void)torque(false);const esp_err_t off=power(false);calibration_released=false;
        if(e==ESP_OK) e=off;
    }
    if(e==ESP_OK && job==TEST_CAL_CAPTURE) {
        if(!test_current(sequence)) e=ESP_ERR_INVALID_STATE;
        else {
            nvs_handle_t n;e=nvs_open("stackchan",NVS_READWRITE,&n);
            if(e==ESP_OK) {
                const pitch_calibration cal={.version=1,.zero=candidate,.direction=direction};
                e=nvs_set_blob(n,"pitch_cal",&cal,sizeof(cal));
                if(e==ESP_OK) e=nvs_commit(n);
                nvs_close(n);
            }
            if(e==ESP_OK) { pitch_zero=candidate;pitch_direction=direction; }
        }
    }
    test_running=false;
    xSemaphoreTake(lock,portMAX_DELAY);
    status.calibration_released=calibration_released;status.pitch_zero=pitch_zero;status.pitch_direction=pitch_direction;
    status.test_raw[0]=raw[0];status.test_raw[1]=raw[1];status.last_error=e;
    status.test_error[0]=status.test_error[1]=e;
    if(sequence==test_generation) status.test_state=e==ESP_OK?SC_TEST_OFF:SC_TEST_FAULT;
    if(raw[0]>=0) status.yaw=(raw[0]-CONFIG_STACKCHAN_YAW_ZERO)*5/16;
    if(raw[1]>=0) status.pitch=pitch_angle(raw[1])/10;
    xSemaphoreGive(lock);
    ESP_LOGI(TAG,"SC_CALIB job=%s result=%s raw=%d/%d pitch_zero=%d pitch_direction=%d released=%d torque_verified_off=%d",
        job==TEST_CAL_RELEASE?"release":job==TEST_CAL_READ?"read":"capture",esp_err_to_name(e),raw[0],raw[1],pitch_zero,pitch_direction,calibration_released,verified_off);
}
static bool motion_current(unsigned sequence)
{
    xSemaphoreTake(lock, portMAX_DELAY);
    const bool current = generation == sequence;
    xSemaphoreGive(lock);
    return current;
}
static esp_err_t motion_wait(unsigned sequence, unsigned ms)
{
    for (unsigned elapsed=0;elapsed<ms;elapsed+=20) {
        if (!motion_current(sequence)) return ESP_ERR_INVALID_STATE;
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    return motion_current(sequence) ? ESP_OK : ESP_ERR_INVALID_STATE;
}
static esp_err_t motion_feedback(unsigned sequence, const sc_limits *limits, int raw[2])
{
    int low[2],high[2];
    for (unsigned a=0;a<2;++a) {
        if (!motion_current(sequence)) return ESP_ERR_INVALID_STATE;
        ESP_RETURN_ON_ERROR(test_read_axis(a,&raw[a],&low[a],&high[a]), TAG, "motion fresh feedback / bounds");
    }
    if (sc_yaw_raw(-limits->yaw_limit*10,CONFIG_STACKCHAN_YAW_ZERO)<low[0] ||
        sc_yaw_raw(limits->yaw_limit*10,CONFIG_STACKCHAN_YAW_ZERO)>high[0] ||
        pitch_target(limits->pitch_min*10)<low[1] || pitch_target(limits->pitch_min*10)>high[1] ||
        pitch_target(limits->pitch_max*10)<low[1] || pitch_target(limits->pitch_max*10)>high[1]) return ESP_ERR_INVALID_ARG;
    return motion_current(sequence) ? ESP_OK : ESP_ERR_INVALID_STATE;
}
static esp_err_t motion_start(unsigned sequence, const sc_limits *limits, int *yaw, int *pitch)
{
    if (!motion_current(sequence)) return ESP_ERR_INVALID_STATE;
    ESP_RETURN_ON_ERROR(power(false), TAG, "motion bus parked");
    ESP_RETURN_ON_ERROR(motion_wait(sequence,250), TAG, "motion off wait cancelled");
    ESP_RETURN_ON_ERROR(power(true), TAG, "motion VM");
    ESP_RETURN_ON_ERROR(motion_wait(sequence,1000), TAG, "motion startup cancelled");
    ESP_RETURN_ON_ERROR(servo_bus_connect(), TAG, "motion UART");
    ESP_RETURN_ON_ERROR(torque(false), TAG, "motion release torque");
    int raw[2];
    ESP_RETURN_ON_ERROR(motion_feedback(sequence,limits,raw), TAG, "motion entry pose");
    for (unsigned a=0;a<2;++a) {
        if (!motion_current(sequence)) return ESP_ERR_INVALID_STATE;
        uint8_t enabled=1;
        ESP_RETURN_ON_ERROR(servo_read(a+1,40,&enabled,1), TAG, "motion torque-off readback");
        if (enabled) return ESP_ERR_INVALID_RESPONSE;
    }
    /* Seed and verify both current targets while torque is confirmed OFF.
     * Enabling torque must not revive a goal from a previous demonstration. */
    for (unsigned a=0;a<2;++a) {
        if (!motion_current(sequence)) return ESP_ERR_INVALID_STATE;
        ESP_RETURN_ON_ERROR(test_goal(a,raw[a]), TAG, "motion seed measured pose");
    }
    if (!motion_current(sequence)) return ESP_ERR_INVALID_STATE;
    ESP_RETURN_ON_ERROR(torque(true), TAG, "motion enable torque");
    *yaw=(raw[0]-CONFIG_STACKCHAN_YAW_ZERO)*50/16;
    *pitch=pitch_angle(raw[1]);
    ESP_LOGI(TAG,"Motion armed from fresh feedback ID1=%d ID2=%d",raw[0],raw[1]);
    return ESP_OK;
}
static void worker(void *arg)
{
    (void)arg;
    sc_motion motion;
    sc_gesture gesture = {0};
    stackchan_status initial;
    stackchan_get_status(&initial);
    sc_motion_init(&motion, &initial.limits, initial.yaw * 10, initial.pitch * 10);
    unsigned seen = 0, ticks = 0, bad_feedback = 0;
    int measured_yaw = initial.yaw * 10, measured_pitch = initial.pitch * 10;
    bool powered = false;
    uint8_t last_rgb[12][3] = {0};
    int test_anchor[2] = {0};
    for (;;) {
        sc_mode wanted; sc_limits limits; int y, p; unsigned current; uint8_t color[3];
        xSemaphoreTake(lock, portMAX_DELAY);
        wanted = desired; limits = status.limits; y = manual_yaw; p = manual_pitch; current = generation;
        memcpy(color,desired_rgb,sizeof(color));
        xSemaphoreGive(lock);
        unsigned job, axis, sequence; int direction;
        xSemaphoreTake(lock, portMAX_DELAY);
        job = test_job; test_job = TEST_NONE; axis = test_axis; direction = test_direction; sequence = test_generation;
        xSemaphoreGive(lock);
        if (job != TEST_NONE) {
            if (powered) { (void)torque(false); (void)power(false); powered = false; }
            sc_motion_mode(&motion, SC_STOP);
            if(job==TEST_CAL_RELEASE || job==TEST_CAL_READ || job==TEST_CAL_CAPTURE) {
                calibration_job(job,sequence,direction);
                /* Ignore the hands used for alignment until the top touch
                 * panel has been fully released after calibration. */
                gesture=(sc_gesture){.seen=7,.latched=true,.held=true};
                stackchan_status after;stackchan_get_status(&after);
                measured_yaw=after.yaw*10;measured_pitch=after.pitch*10;
                xSemaphoreTake(lock,portMAX_DELAY);
                if(test_generation==sequence && desired==SC_STOP) seen=generation;
                xSemaphoreGive(lock);
                continue;
            }
            if(calibration_released) {
                (void)torque(false);(void)power(false);calibration_released=false;
                xSemaphoreTake(lock,portMAX_DELAY);status.calibration_released=false;xSemaphoreGive(lock);
            }
            if (job == TEST_UARTCHECK) { uart_check(sequence); continue; }
            motor_test(job, axis, direction, sequence, test_anchor);
            stackchan_status after; stackchan_get_status(&after);
            measured_yaw = after.yaw * 10; measured_pitch = after.pitch * 10;
            continue;
        }
        motion.limits = limits;
        if (current != seen) {
            seen = current;
            if(calibration_released) {
                (void)torque(false);(void)power(false);calibration_released=false;
                xSemaphoreTake(lock,portMAX_DELAY);status.calibration_released=false;xSemaphoreGive(lock);
            }
            const bool wants_motor = wanted == SC_IDLE || wanted == SC_DANCE || wanted == SC_ALERT || wanted == SC_MANUAL;
            esp_err_t e = ESP_OK;
            if (wants_motor) {
                int yaw = 0, pitch = 0;
                if (!powered) e = motion_start(current,&limits,&yaw,&pitch);
                else {
                    /* A mode switch uses actual feedback too. Do not treat
                     * the previous animation's last goal as the head pose. */
                    int raw[2];e=motion_feedback(current,&limits,raw);
                    if(e==ESP_OK) {
                        yaw=(raw[0]-CONFIG_STACKCHAN_YAW_ZERO)*50/16;
                        pitch=pitch_angle(raw[1]);
                        ESP_LOGI(TAG,"Motion switch anchored at ID1=%d ID2=%d",raw[0],raw[1]);
                    }
                }
                xSemaphoreTake(lock, portMAX_DELAY);
                bool still_requested = generation == current;
                xSemaphoreGive(lock);
                if(!still_requested) { (void)torque(false); (void)power(false); powered=false; continue; }
                if (e == ESP_OK) { measured_yaw = yaw; measured_pitch = pitch; sc_motion_init(&motion, &limits, yaw, pitch); powered = true; bad_feedback=0; }
            } else if (!wants_motor && powered) {
                e = torque(false);
                if (e == ESP_OK) e = power(false);
                powered = false;
            }
            if (e != ESP_OK) { set_error(e); powered = false; sc_motion_mode(&motion, SC_STOP); }
            else if (wanted == SC_MANUAL) sc_motion_manual(&motion, y, p);
            else if (wanted == SC_RGB) sc_motion_rgb(&motion,color[0],color[1],color[2]);
            else sc_motion_mode(&motion, wanted);
        }
        const unsigned tick_ms=wanted==SC_NIGHT?10:20;
        sc_motion_tick(&motion, tick_ms, esp_random());
        esp_err_t error = ESP_OK;
        if (powered && ticks % 2 == 0) error = move(&motion);
        if (memcmp(last_rgb, motion.rgb, sizeof(last_rgb))) {
            const esp_err_t e = leds(motion.rgb);
            if (e == ESP_OK) memcpy(last_rgb, motion.rgb, sizeof(last_rgb));
            else error = e;
        }
        if (powered && ticks % 50 == 0) {
            if (position(&measured_yaw, &measured_pitch) != ESP_OK) { if (++bad_feedback >= 2) error = ESP_ERR_INVALID_RESPONSE; }
            else bad_feedback = 0;
        }
        if (error != ESP_OK) { set_error(error); powered = false; sc_motion_mode(&motion, SC_STOP); }
        if (top && !calibration_released) {
            uint8_t raw;
            const esp_err_t e = read_reg(top, 0x10, &raw, 1);
            /* SI12T channels are back/middle/front, two bits of intensity each. */
            const unsigned zones = e == ESP_OK ? (((raw & 0x30) != 0) | (((raw & 0x0c) != 0) << 1) | (((raw & 3) != 0) << 2)) : 0;
            int direction = sc_gesture_update(&gesture, zones, (uint32_t)(esp_timer_get_time() / 1000));
            if (direction == 2) stackchan_set_mode(SC_STOP);
            else if (direction) stackchan_cycle(direction);
        }
        xSemaphoreTake(lock, portMAX_DELAY);
        status.mode = motion.mode; status.yaw = measured_yaw / 10; status.pitch = measured_pitch / 10;
        xSemaphoreGive(lock);
        ++ticks;
        vTaskDelay(pdMS_TO_TICKS(tick_ms));
    }
}

esp_err_t stackchan_init(void)
{
    if (worker_task) return ESP_OK;
    if (!lock) lock = xSemaphoreCreateMutex();
    if (!lock) return ESP_ERR_NO_MEM;
    load_limits(&status.limits);
    status.pitch_zero=pitch_zero;status.pitch_direction=pitch_direction;
    nvs_handle_t saved;
    if (nvs_open("stackchan", NVS_READONLY, &saved) == ESP_OK) {
        size_t bytes = sizeof(diagnostic);
        if (nvs_get_blob(saved, "last_test", &diagnostic, &bytes) != ESP_OK || bytes != sizeof(diagnostic) || diagnostic.version != 2)
            memset(&diagnostic, 0, sizeof(diagnostic));
        nvs_close(saved);
    }
    ESP_RETURN_ON_ERROR(bsp_i2c_init(), TAG, "board I2C");
    i2c_master_bus_handle_t bus = bsp_i2c_get_handle();
    const i2c_device_config_t ina_cfg = {.dev_addr_length=I2C_ADDR_BIT_LEN_7,.device_address=0x41,.scl_speed_hz=100000};
    if (!battery_monitor && i2c_master_probe(bus, 0x41, 50) == ESP_OK)
        (void)i2c_master_bus_add_device(bus, &ina_cfg, &battery_monitor);
    ESP_RETURN_ON_ERROR(i2c_master_probe(bus, 0x6f, 100), TAG, "StackChan Body not detected");
    const i2c_device_config_t body_cfg = {.dev_addr_length = I2C_ADDR_BIT_LEN_7, .device_address = 0x6f, .scl_speed_hz = 100000};
    if (!body) ESP_RETURN_ON_ERROR(i2c_master_bus_add_device(bus, &body_cfg, &body), TAG, "attach body");
    ESP_RETURN_ON_ERROR(power(false), TAG, "motor power off");
    /* Match official HAL: configure VM output/pull-up, without overriding
     * its drive mode. Only RGB explicitly requests push-pull. */
    ESP_RETURN_ON_ERROR(body_bit(0x09, 0, true), TAG, "VM pull-up");
    ESP_RETURN_ON_ERROR(body_bit(0x0b, 0, false), TAG, "VM pull-down off");
    ESP_RETURN_ON_ERROR(body_bit(0x03, 0, true), TAG, "VM enable output");
    uint8_t motor_output;
    ESP_RETURN_ON_ERROR(read_reg(body, 0x05, &motor_output, 1), TAG, "VM off readback");
    if (motor_output & 1) return ESP_ERR_INVALID_STATE;
    ESP_LOGI(TAG, "Motor VM off verified: Body OUT0=%02x; no startup movement", motor_output);
    ESP_RETURN_ON_ERROR(rgb_supply_enable(bus), TAG, "RGB BUS_5V supply");
    ESP_RETURN_ON_ERROR(body_bit(0x03, 13, true), TAG, "RGB output");
    ESP_RETURN_ON_ERROR(body_bit(0x0b, 13, false), TAG, "RGB pull-down off");
    ESP_RETURN_ON_ERROR(body_bit(0x09, 13, true), TAG, "RGB pull-up");
    ESP_RETURN_ON_ERROR(body_bit(0x13, 13, false), TAG, "RGB push-pull");
    ESP_RETURN_ON_ERROR(write_reg(body, 0x24, 12), TAG, "set LED count");
    const uint8_t dark[12][3] = {0};
    ESP_RETURN_ON_ERROR(leds(dark), TAG, "LEDs off");
    status.body = true;
    esp_err_t e = ESP_OK;
#if CONFIG_STACKCHAN_MOTORS_ENABLED
    /* UART's matrix RX path enables the pad input but does not select its GPIO
     * function. Explicitly release RTC/LP routing on P4's LPG12 before routing
     * HP UART1 RX. This is required independently of a successful set_pin(). */
    ESP_LOGI(TAG, "Servo pads before GPIO/LP mux reset:");
    gpio_dump_io_configuration(stdout, (1ULL << 39) | (1ULL << 12));
    ESP_RETURN_ON_ERROR(gpio_reset_pin(GPIO_NUM_39), TAG, "servo TX GPIO reset");
    const gpio_config_t rx = {.pin_bit_mask=1ULL << 12,.mode=GPIO_MODE_INPUT,.pull_up_en=GPIO_PULLUP_ENABLE,
        .pull_down_en=GPIO_PULLDOWN_DISABLE,.intr_type=GPIO_INTR_DISABLE};
    ESP_RETURN_ON_ERROR(gpio_config(&rx), TAG, "servo RX GPIO/LP mux reset");
    const uart_config_t uart = {.baud_rate = 1000000, .data_bits = UART_DATA_8_BITS,
        .parity = UART_PARITY_DISABLE, .stop_bits = UART_STOP_BITS_1, .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT};
    ESP_RETURN_ON_ERROR(uart_driver_install(SERVO_UART, 256, 0, 16, &uart_events, 0), TAG, "servo UART");
    ESP_RETURN_ON_ERROR(uart_param_config(SERVO_UART, &uart), TAG, "servo UART config");
    ESP_RETURN_ON_ERROR(uart_set_rx_full_threshold(SERVO_UART, 1), TAG, "servo RX short frames");
    ESP_RETURN_ON_ERROR(uart_set_rx_timeout(SERVO_UART, 2), TAG, "servo RX timeout");
    ESP_RETURN_ON_ERROR(line_counter_init(0,39), TAG, "TX edge monitor");
    ESP_RETURN_ON_ERROR(line_counter_init(1,12), TAG, "RX edge monitor");
    ESP_RETURN_ON_ERROR(servo_bus_park(), TAG, "park servo bus until VM startup");
    ESP_LOGI(TAG, "Servo UART1 1000000 8N1 allocated; TX39/RX12 floating until VM startup");
    gpio_dump_io_configuration(stdout, (1ULL << 39) | (1ULL << 12));
    servo_uart_ready = true;
    status.motor_test_enabled = true;
#if CONFIG_STACKCHAN_MOTOR_TEST_ONLY
    status.motor_test_only = true;
#endif
    ESP_LOGI(TAG,"Offline motor diagnostics available; VM off, no startup probe, test-only=%d",status.motor_test_only);
#else
    ESP_LOGI(TAG,"RGB-only build: VM remains off; servo UART and startup probe disabled");
#endif
    /* A saved successful explicit detection opens the controls, but never
     * resumes motion. Every request re-reads feedback and seeds fresh goals. */
    status.servos = servo_uart_ready && !status.motor_test_only && diagnostic.version==2 &&
        diagnostic.power_error==ESP_OK && diagnostic.off_error==ESP_OK &&
        diagnostic.link[0].error==ESP_OK && diagnostic.link[1].error==ESP_OK &&
        diagnostic.link[0].raw>=0 && diagnostic.link[0].raw<=1000 &&
        diagnostic.link[1].raw>=0 && diagnostic.link[1].raw<=1000;
    status.last_error = ESP_OK;
    status.test_raw[0] = status.test_raw[1] = -1;
    if (i2c_master_probe(bus, 0x68, 100) == ESP_OK) {
        const i2c_device_config_t cfg = {.dev_addr_length = I2C_ADDR_BIT_LEN_7, .device_address = 0x68, .scl_speed_hz = 100000};
        e = i2c_master_bus_add_device(bus, &cfg, &top);
        for (uint8_t reg = 0x0a; e == ESP_OK && reg <= 0x0f; ++reg) e = write_reg(top, reg, 0);
        for (uint8_t reg = 2; e == ESP_OK && reg <= 7; ++reg) e = write_reg(top, reg, 0x33);
        if (e == ESP_OK) e = write_reg(top, 0x08, 0x22);
        if (e == ESP_OK) e = write_reg(top, 0x09, 0x03);
        status.touch = e == ESP_OK;
        if (e != ESP_OK && top) { i2c_master_bus_rm_device(top); top = NULL; }
    }
    if (xTaskCreate(worker, "stackchan", 6144, NULL, 3, &worker_task) != pdPASS) return ESP_ERR_NO_MEM;
    ESP_LOGI(TAG, "body=0x6F servos=%d touch=0x68/%d; starts stopped", status.servos, status.touch);
    return ESP_OK;
}
esp_err_t stackchan_set_mode(sc_mode mode)
{
    if (!lock || mode < SC_STOP || mode >= SC_MANUAL) return ESP_ERR_INVALID_ARG;
    xSemaphoreTake(lock, portMAX_DELAY);
    const bool needs_servo = mode == SC_IDLE || mode == SC_DANCE || mode == SC_ALERT;
    const esp_err_t e = !status.body ? ESP_ERR_NOT_FOUND : needs_servo &&
        (!status.servos || status.motor_test_only || status.calibration_released) ? ESP_ERR_INVALID_STATE : ESP_OK;
    if (e == ESP_OK) {
        desired = mode; ++generation; status.last_error = ESP_OK;
        ++test_generation; test_job = TEST_NONE; status.test_state = SC_TEST_OFF;
    }
    xSemaphoreGive(lock);
    return e;
}
esp_err_t stackchan_cycle(int direction)
{
    if (!lock) return ESP_ERR_INVALID_STATE;
    xSemaphoreTake(lock, portMAX_DELAY);
    const sc_mode mode = sc_mode_cycle(desired, direction);
    xSemaphoreGive(lock);
    return stackchan_set_mode(mode);
}
esp_err_t stackchan_set_rgb(uint8_t red,uint8_t green,uint8_t blue)
{
    if (!lock) return ESP_ERR_INVALID_STATE;
    xSemaphoreTake(lock,portMAX_DELAY);
    const esp_err_t e=status.body ? ESP_OK : ESP_ERR_NOT_FOUND;
    if(e==ESP_OK) {
        desired_rgb[0]=red;desired_rgb[1]=green;desired_rgb[2]=blue;
        desired=SC_RGB;status.last_error=ESP_OK;++generation;
        ++test_generation;test_job=TEST_NONE;status.test_state=SC_TEST_OFF;
    }
    xSemaphoreGive(lock);return e;
}
esp_err_t stackchan_manual(int yaw, int pitch)
{
    if (!lock) return ESP_ERR_INVALID_STATE;
    xSemaphoreTake(lock, portMAX_DELAY);
    const bool allowed = status.servos && !status.motor_test_only && !status.calibration_released;
    esp_err_t e = !allowed ? ESP_ERR_INVALID_STATE : ESP_ERR_INVALID_ARG;
    if (allowed && yaw >= -status.limits.yaw_limit && yaw <= status.limits.yaw_limit && pitch >= status.limits.pitch_min && pitch <= status.limits.pitch_max) {
        desired = SC_MANUAL; manual_yaw = yaw; manual_pitch = pitch; ++generation; status.last_error = ESP_OK; e = ESP_OK;
    }
    xSemaphoreGive(lock);
    return e;
}
static esp_err_t test_enqueue(unsigned job, unsigned axis, int direction)
{
    if (!lock) return ESP_ERR_INVALID_STATE;
    xSemaphoreTake(lock, portMAX_DELAY);
    esp_err_t e = ESP_OK;
    if (!status.body || !servo_uart_ready || !status.motor_test_enabled || status.test_state == SC_TEST_BUSY)
        e = ESP_ERR_INVALID_STATE;
    else if ((job==TEST_CAL_READ || job==TEST_CAL_CAPTURE) && !status.calibration_released) e=ESP_ERR_INVALID_STATE;
    else if (job==TEST_JOG && status.calibration_released) e=ESP_ERR_INVALID_STATE;
    else if (job == TEST_JOG && status.test_state != SC_TEST_READY) e = ESP_ERR_INVALID_STATE;
    if (e == ESP_OK) {
        desired = SC_STOP; ++generation;
        test_job = job; test_axis = axis; test_direction = direction; ++test_generation;
        status.test_state = SC_TEST_BUSY; status.last_error = ESP_OK;
    }
    xSemaphoreGive(lock);
    return e;
}
esp_err_t stackchan_test_detect(void) { return test_enqueue(TEST_DETECT, 0, 0); }
esp_err_t stackchan_calibration_release(void) { return test_enqueue(TEST_CAL_RELEASE,0,0); }
esp_err_t stackchan_calibration_read(void) { return test_enqueue(TEST_CAL_READ,0,0); }
esp_err_t stackchan_calibration_capture(int direction) {
    if(direction!=1 && direction!=-1) return ESP_ERR_INVALID_ARG;
    return test_enqueue(TEST_CAL_CAPTURE,0,direction);
}
esp_err_t stackchan_uart_check(void)
{
    if (!lock) return ESP_ERR_INVALID_STATE;
    xSemaphoreTake(lock,portMAX_DELAY);
    const esp_err_t e=servo_uart_ready && status.test_state!=SC_TEST_BUSY ? ESP_OK : ESP_ERR_INVALID_STATE;
    if (e==ESP_OK) {
        desired=SC_STOP; ++generation; ++test_generation; test_job=TEST_UARTCHECK;
        status.test_state=SC_TEST_BUSY;
    }
    xSemaphoreGive(lock); return e;
}
esp_err_t stackchan_test_jog(unsigned axis, int direction)
{
    if (axis > 1 || (direction != -1 && direction != 1)) return ESP_ERR_INVALID_ARG;
    return test_enqueue(TEST_JOG, axis, direction);
}
esp_err_t stackchan_set_limits(const sc_limits *limits)
{
    if (!lock || !sc_limits_valid(limits)) return ESP_ERR_INVALID_ARG;
    nvs_handle_t n;
    esp_err_t e = nvs_open("stackchan", NVS_READWRITE, &n);
    if (e != ESP_OK) return e;
    e = nvs_set_blob(n, "limits", limits, sizeof(*limits));
    if (e == ESP_OK) e = nvs_commit(n);
    nvs_close(n);
    if (e == ESP_OK) { xSemaphoreTake(lock, portMAX_DELAY); status.limits = *limits; ++generation; xSemaphoreGive(lock); }
    return e;
}
void stackchan_get_status(stackchan_status *out)
{
    if (!out) return;
    if (!lock) { memset(out, 0, sizeof(*out)); out->last_error = ESP_ERR_INVALID_STATE; return; }
    xSemaphoreTake(lock, portMAX_DELAY); *out = status; xSemaphoreGive(lock);
    out->motion_usb_blocked = false; /* Legacy status field; USB no longer gates motion. */
}
void stackchan_get_diagnostic(stackchan_diagnostic *out)
{
    if (!out) return;
    if (!lock) { memset(out, 0, sizeof(*out)); return; }
    xSemaphoreTake(lock, portMAX_DELAY); *out = diagnostic; xSemaphoreGive(lock);
}
