// SPDX-License-Identifier: GPL-3.0-or-later
#include "stackchan_ui.h"
#include "corep4x_stackchan.h"
#if COREP4X_C6_NETWORK
#include "corep4x_network.h"
#endif
#include <stdio.h>
static lv_obj_t *state_label, *feedback, *network_label;
static lv_obj_t *yaw_slider, *pitch_slider, *limit_slider, *pitch_min_slider, *pitch_max_slider, *rgb_slider;
static bool initialized_sliders;
static lv_obj_t *slider_labels[6];
static lv_obj_t *motor_controls[6];
static lv_obj_t *test_panel, *test_label, *test_feedback, *test_detect, *test_jogs[4];
static const char *slider_names[]={"Head yaw", "Head pitch", "Yaw limit (+/-)", "Minimum pitch", "Maximum pitch", "RGB brightness (%)"};
static void slider_caption(lv_event_t *event)
{
    unsigned id=(unsigned)(uintptr_t)lv_event_get_user_data(event);
    lv_label_set_text_fmt(slider_labels[id],"%s: %d",slider_names[id],(int)lv_slider_get_value(lv_event_get_target(event)));
}
static lv_obj_t *text(lv_obj_t *parent, const char *value, int y, int width)
{
    lv_obj_t *label = lv_label_create(parent);
    lv_label_set_text(label, value); lv_obj_set_pos(label, 16, y); lv_obj_set_width(label, width - 32);
    lv_obj_set_style_text_font(label, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(label, lv_color_hex(0xe8eef3), 0);
    return label;
}
static void result(esp_err_t error)
{
    if (!feedback) return;
    const char *message=error==ESP_OK ? "Applied" : esp_err_to_name(error);
    lv_label_set_text(feedback,message);
}
static void mode_event(lv_event_t *event) { result(stackchan_set_mode((sc_mode)(intptr_t)lv_event_get_user_data(event))); }
static void rgb_event(lv_event_t *event)
{
    const unsigned channel=(unsigned)(uintptr_t)lv_event_get_user_data(event);
    result(stackchan_set_rgb(channel==0?255:0,channel==1?255:0,channel==2?255:0));
}
static void center_event(lv_event_t *event)
{
    (void)event; stackchan_status s; stackchan_get_status(&s);
    const int pitch=sc_neutral_pitch(&s.limits);
    const esp_err_t e=stackchan_manual(0,pitch);result(e);
    if(e==ESP_OK) {
        lv_slider_set_value(yaw_slider,0,LV_ANIM_OFF);lv_slider_set_value(pitch_slider,pitch,LV_ANIM_OFF);
        lv_label_set_text_fmt(slider_labels[0],"%s: 0",slider_names[0]);
        lv_label_set_text_fmt(slider_labels[1],"%s: %d",slider_names[1],pitch);
    }
}
static void slider_event(lv_event_t *event)
{
    const intptr_t id = (intptr_t)lv_event_get_user_data(event);
    if (id < 2) {
        result(stackchan_manual(lv_slider_get_value(yaw_slider), lv_slider_get_value(pitch_slider)));
    } else {
        sc_limits limits = {.yaw_limit = lv_slider_get_value(limit_slider), .pitch_min = lv_slider_get_value(pitch_min_slider),
            .pitch_max = lv_slider_get_value(pitch_max_slider), .brightness = (unsigned)lv_slider_get_value(rgb_slider)};
        esp_err_t e=stackchan_set_limits(&limits); result(e);
        if(e==ESP_OK) {
            lv_slider_set_range(yaw_slider,-limits.yaw_limit,limits.yaw_limit);
            lv_slider_set_range(pitch_slider,limits.pitch_min,limits.pitch_max);
        }
    }
}
static lv_obj_t *slider(lv_obj_t *parent, const char *name, int y, int width, int low, int high, int value, intptr_t id)
{
    (void)name;
    slider_labels[id]=text(parent, "", y, width);
    lv_label_set_text_fmt(slider_labels[id],"%s: %d",slider_names[id],value);
    lv_obj_t *obj = lv_slider_create(parent);
    lv_obj_set_size(obj, width - 64, 20); lv_obj_set_pos(obj, 32, y + 36);
    lv_slider_set_range(obj, low, high); lv_slider_set_value(obj, value, LV_ANIM_OFF);
    lv_obj_set_ext_click_area(obj, 12);
    lv_obj_set_style_bg_color(obj, lv_color_hex(0x70c6ad), LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(obj, lv_color_hex(0x70c6ad), LV_PART_KNOB);
    lv_obj_add_event_cb(obj, slider_event, LV_EVENT_RELEASED, (void *)id);
    lv_obj_add_event_cb(obj, slider_caption, LV_EVENT_VALUE_CHANGED, (void *)id);
    return obj;
}
static lv_obj_t *button(lv_obj_t *parent, const char *caption, int x, int y, int width, sc_mode mode)
{
    lv_obj_t *obj = lv_button_create(parent);
    lv_obj_set_pos(obj, x, y); lv_obj_set_size(obj, width, 48);
    lv_obj_set_style_bg_color(obj, lv_color_hex(mode == SC_STOP ? 0xffb6a3 : 0x24413e), 0);
    lv_obj_t *label = lv_label_create(obj); lv_label_set_text(label, caption); lv_obj_center(label);
    lv_obj_set_style_text_font(label, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(label, lv_color_hex(mode == SC_STOP ? 0x101820 : 0xe8eef3), 0);
    if (mode == SC_MANUAL) lv_obj_add_event_cb(obj, center_event, LV_EVENT_CLICKED, NULL);
    else lv_obj_add_event_cb(obj, mode_event, LV_EVENT_CLICKED, (void *)(intptr_t)mode);
    return obj;
}
static void test_action(lv_event_t *event)
{
    const int action = (int)(intptr_t)lv_event_get_user_data(event);
    esp_err_t e;
    if (action == 0) e = stackchan_test_detect();
    else if (action <= 4) e = stackchan_test_jog((action - 1) / 2, action % 2 ? -1 : 1);
    else e = stackchan_set_mode(SC_STOP);
    lv_label_set_text(test_feedback, e == ESP_OK ? action == 0 ? "Reading both IDs..." : action <= 4 ? "One small step..." : "Stopped; detect again to arm" : "Cannot start; check status above.");
    if (action == 6) lv_obj_add_flag(test_panel, LV_OBJ_FLAG_HIDDEN);
    stackchan_ui_refresh();
}
static lv_obj_t *test_button(const char *caption, int x, int y, int width, int action)
{
    lv_obj_t *obj = button(test_panel, caption, x, y, width, SC_STOP);
    lv_obj_remove_event_cb(obj, mode_event);
    lv_obj_add_event_cb(obj, test_action, LV_EVENT_CLICKED, (void *)(intptr_t)action);
    return obj;
}
static void test_open(lv_event_t *event)
{
    (void)event;
    result(stackchan_set_mode(SC_STOP));
    if (!test_panel) {
        test_panel = lv_obj_create(lv_screen_active());
        lv_obj_set_size(test_panel, LV_PCT(100), LV_PCT(100)); lv_obj_set_pos(test_panel, 0, 0);
        lv_obj_set_style_bg_color(test_panel, lv_color_hex(0x101820), 0);
        lv_obj_set_style_pad_all(test_panel, 0, 0); lv_obj_set_style_border_width(test_panel, 0, 0);
        lv_obj_remove_flag(test_panel, LV_OBJ_FLAG_SCROLLABLE);
        text(test_panel, "Motor test (USB-C allowed)", 14, 480);
        text(test_panel, "USB connections may stay in place.\nDetect reads positions; no centering.\nSTOP cancels motion.", 48, 480);
        test_label = text(test_panel, "Motor power off", 128, 480);
        test_detect = test_button("Detect motors", 16, 202, 448, 0);
        test_jogs[0] = test_button("Yaw -2 deg", 16, 262, 216, 1);
        test_jogs[1] = test_button("Yaw +2 deg", 248, 262, 216, 2);
        test_jogs[2] = test_button("Pitch -2 deg", 16, 318, 216, 3);
        test_jogs[3] = test_button("Pitch +2 deg", 248, 318, 216, 4);
        test_feedback = text(test_panel, "Each press: one axis; then power off.", 378, 480);
        test_button("STOP", 16, 422, 216, 5);
        test_button("Back", 248, 422, 216, 6);
    }
    lv_obj_remove_flag(test_panel, LV_OBJ_FLAG_HIDDEN); lv_obj_move_foreground(test_panel);
    stackchan_ui_refresh();
}
void stackchan_ui_close_test(void)
{
    if (test_panel && !lv_obj_has_flag(test_panel, LV_OBJ_FLAG_HIDDEN)) {
        (void)stackchan_set_mode(SC_STOP);
        lv_obj_add_flag(test_panel, LV_OBJ_FLAG_HIDDEN);
    }
}
void stackchan_ui_body(lv_obj_t *parent, int width)
{
    state_label = text(parent, "Detecting StackChan Body...", 0, width);
    int w = (width - 48) / 3;
    static const char *colors[]={"Red","Green","Blue"};
    for(unsigned i=0;i<3;++i) {
        lv_obj_t *test=button(parent,colors[i],16+(int)i*(w+8),58,w,SC_RGB);
        lv_obj_remove_event_cb(test,mode_event);
        lv_obj_add_event_cb(test,rgb_event,LV_EVENT_CLICKED,(void *)(uintptr_t)i);
    }
    motor_controls[0]=button(parent, "Idle", 16, 114, w, SC_IDLE);
    motor_controls[1]=button(parent, "Dance", 24 + w, 114, w, SC_DANCE);
    button(parent, "Night", 32 + w*2, 114, w, SC_NIGHT);
    motor_controls[2]=button(parent, "Alert", 16, 170, w, SC_ALERT);
    button(parent, "STOP", 24 + w, 170, w, SC_STOP);
    motor_controls[3]=button(parent, "Center", 32 + w*2, 170, w, SC_MANUAL);
    lv_obj_t *test = button(parent, "Motor test", 16, 226, width - 32, SC_STOP);
    lv_obj_remove_event_cb(test, mode_event); lv_obj_add_event_cb(test, test_open, LV_EVENT_CLICKED, NULL);
    feedback = text(parent, "Red / Green / Blue: solid RGB test", 288, width);
    rgb_slider = slider(parent, "RGB brightness (0 - 100%)", 332, width, 0, 100, 30, 5);
    yaw_slider = slider(parent, "Head left / right", 412, width, -128, 128, 0, 0);motor_controls[4]=yaw_slider;
    pitch_slider = slider(parent, "Head up / down", 492, width, 5, 85, 5, 1);motor_controls[5]=pitch_slider;
    limit_slider = slider(parent, "Yaw range (10 - 128 degrees each side)", 572, width, 10, 128, 128, 2);
    pitch_min_slider = slider(parent, "Minimum pitch (5 - 84 degrees)", 672, width, 5, 84, 5, 3);
    pitch_max_slider = slider(parent, "Maximum pitch (6 - 85 degrees)", 752, width, 6, 85, 85, 4);
    text(parent, "Demos start from the current head pose.\nCenter: return to the forward pose.\nUSB / CarPlay may stay connected.\nNight: RGB breathing, motors off.\nSTOP: lights off and motors off.", 832, width);
    lv_obj_set_scroll_dir(parent, LV_DIR_VER);
}
void stackchan_ui_network(lv_obj_t *parent, int width)
{
    network_label = text(parent, "Starting C6 AddOn...", 0, width);
    text(parent, "Body web / Siri controls\n1. Join Carplay-Core-P4X.\n2. Open http://stackchan.local\n   or http://192.168.4.1 in Safari.\n3. Set your existing 2.4 GHz Wi-Fi\n   on the page (optional).\n4. Phone on the same LAN: use\n   http://stackchan.local\n5. Add the new Siri shortcuts.\n\nThe original AP stays available.\nIt does not share Internet access.\nUSB / CarPlay may stay connected.\nWireless CarPlay is in development.", 280, width);
    lv_obj_set_scroll_dir(parent, LV_DIR_VER);
}
void stackchan_ui_refresh(void)
{
    stackchan_status s; stackchan_get_status(&s);
    if (test_panel) {
        static const char *states[] = {"Motor power off", "Reading / moving...", "Ready: small steps only (+/-5 deg)", "Detect motors again", "Test failed; motion disabled"};
        lv_label_set_text_fmt(test_label, "%s\nID1 raw %d | %s (%d)\nID2 raw %d | %s (%d)", states[s.test_state],
            s.test_raw[0], s.test_error[0] == ESP_ERR_TIMEOUT ? "no reply" : s.test_error[0] ? "error" : s.test_raw[0] < 0 ? "unread" : "OK", s.test_error[0],
            s.test_raw[1], s.test_error[1] == ESP_ERR_TIMEOUT ? "no reply" : s.test_error[1] ? "error" : s.test_raw[1] < 0 ? "unread" : "OK", s.test_error[1]);
        if (s.test_state == SC_TEST_READY) lv_label_set_text(test_feedback, "Each press: one axis; then power off.");
        else if (s.test_state == SC_TEST_USB) lv_label_set_text(test_feedback, "Detect motors again.");
        else if (s.test_state == SC_TEST_FAULT) {
            stackchan_diagnostic d; stackchan_get_diagnostic(&d);
            if (d.version && d.off_error) lv_label_set_text(test_feedback, "VM off unconfirmed. Power down.");
            else if (d.version && !d.battery_error[1])
                lv_label_set_text_fmt(test_feedback, "Body %dmV | RX %u / %u bytes", d.battery_mv[1], d.link[0].count, d.link[1].count);
            else lv_label_set_text(test_feedback, "Test failed. Details saved for USB.");
            if (!d.off_error && d.search_count) lv_label_set_text_fmt(test_feedback,"Found ID%u @ %u baud; details saved",d.found[0].id,d.found[0].baud);
        }
        for (unsigned i = 0; i < 4; ++i) {
            if (s.test_state == SC_TEST_READY) lv_obj_remove_state(test_jogs[i], LV_STATE_DISABLED);
            else lv_obj_add_state(test_jogs[i], LV_STATE_DISABLED);
        }
        if (s.motor_test_enabled && s.test_state != SC_TEST_BUSY) lv_obj_remove_state(test_detect, LV_STATE_DISABLED);
        else lv_obj_add_state(test_detect, LV_STATE_DISABLED);
    }
    if (state_label) {
        if (!s.body) lv_label_set_text(state_label, "StackChan Body not detected");
        else if(s.last_error!=ESP_OK) lv_label_set_text_fmt(state_label,"%s | Yaw %d / Pitch %d\nMotor fault %d | Touch %s",sc_mode_name(s.mode),s.yaw,s.pitch,s.last_error,s.touch?"ready":"offline");
        else lv_label_set_text_fmt(state_label, "%s | RGB brightness %u%%\nMotors %s | Top touch %s", sc_mode_name(s.mode), s.limits.brightness,
            s.calibration_released ? "released" : s.servos ? "ready" : "disabled", s.touch ? "ready" : "offline");
    }
    for(unsigned i=0;i<6;++i) if(motor_controls[i]) {
        if(s.servos && !s.motor_test_only && !s.calibration_released) lv_obj_remove_state(motor_controls[i],LV_STATE_DISABLED);
        else lv_obj_add_state(motor_controls[i],LV_STATE_DISABLED);
    }
    if (!initialized_sliders && s.body && limit_slider) {
        lv_slider_set_value(limit_slider, s.limits.yaw_limit, LV_ANIM_OFF);
        lv_slider_set_value(pitch_min_slider, s.limits.pitch_min, LV_ANIM_OFF);
        lv_slider_set_value(pitch_max_slider, s.limits.pitch_max, LV_ANIM_OFF);
        lv_slider_set_value(rgb_slider, s.limits.brightness, LV_ANIM_OFF);
        lv_slider_set_range(yaw_slider, -s.limits.yaw_limit, s.limits.yaw_limit);
        lv_slider_set_range(pitch_slider, s.limits.pitch_min, s.limits.pitch_max);
        const int pitch=sc_neutral_pitch(&s.limits);
        lv_slider_set_value(yaw_slider,0,LV_ANIM_OFF);lv_slider_set_value(pitch_slider,pitch,LV_ANIM_OFF);
        const int values[]={0,pitch,s.limits.yaw_limit,s.limits.pitch_min,s.limits.pitch_max,(int)s.limits.brightness};
        for(unsigned i=0;i<6;++i) lv_label_set_text_fmt(slider_labels[i],"%s: %d",slider_names[i],values[i]);
        initialized_sliders = true;
    }
    if (network_label) {
#if COREP4X_C6_NETWORK
        corep4x_network_status n; corep4x_network_get_status(&n);
        lv_label_set_text_fmt(network_label, "C6 Wi-Fi: %s\nAP: %s\nPassword: %s\n%s\nLAN: %s\nIP: %s",
            corep4x_network_ready() ? "ready" : "starting / unavailable", corep4x_network_ssid(),
            corep4x_network_password(), corep4x_network_url(), n.connected ? "connected" : n.paused ? "paused" : n.configured ? "connecting / failed" : "not configured", n.connected ? n.station_ip : "--");
#else
        lv_label_set_text(network_label, "C6 network not included in this build");
#endif
    }
}
