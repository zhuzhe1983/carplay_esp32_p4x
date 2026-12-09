#include "app_ui.h"
#include "bsp/board.h"
#include "carplay_video_profile.h"
#include "driver/ppa.h"
#include "esp_cache.h"
#include "esp_lcd_mipi_dsi.h"
#include "esp_lcd_panel_ops.h"
#include "esp_log.h"
#include "esp_lvgl_port.h"
#include "airplay_host_ui.h"
#include "airplay_control_port.h"
#include "audio_output.h"
#include "pairing_reset.h"
#include "esp_timer.h"
#include "esp_app_desc.h"
#include "nvs.h"
#include "nvs_flash.h"
#if CONFIG_BOARD_M5STACK_COREP4X
#include "stackchan_ui.h"
#include "corep4x_stackchan.h"
#include "corep4x_display_options.h"
#include "esp_system.h"
#endif
#if CONFIG_COREP4X_WIRELESS_CARPLAY
#include "corep4x_bt.h"
static lv_obj_t *bt_overlay,*bt_pair_number;
static bool bt_dialog_open;
static uint32_t bt_number_shown;
#endif
#include <stdio.h>
#include <string.h>
/* Product UI: night-friendly neutrals, one accent, 8 px spacing.
 * All objects and source pixels are accessed under the LVGL port lock. */
#define UI_BG 0x101820
#define UI_TEXT 0xe8eef3
#define UI_MUTED 0xaab8c5
#define UI_ACCENT 0x70c6ad
#define UI_ERROR 0xffb6a3
#define TOUCH_READ_MS 10
#if CONFIG_BOARD_M5STACK_COREP4X
#define UI_FONT (&lv_font_montserrat_20)
#define UI_HEADING_FONT (&lv_font_montserrat_28)
#else
#define UI_FONT (&lv_font_montserrat_28)
#define UI_HEADING_FONT (&lv_font_montserrat_40)
#endif
static bool compact;
static int margin;
static lv_obj_t *title,*detail,*mode,*brand;
static lv_obj_t *local_settings_button;
static lv_obj_t *pair_button,*pair_overlay,*pair_confirm,*pair_condition;
static cp_stage ui_stage=CP_DETACHED;
static bool pair_dialog_open,pair_busy;
static int64_t pair_started_at,pair_wait_at;
static lv_display_t *display;
/* Video bypasses LVGL: frames are converted at their own size, then PPA scales
 * and rotates them into the panel frame buffer that is not on screen. */
static esp_lcd_panel_handle_t panel;
static ppa_client_handle_t scaler;
static void *framebuffers[2];
static unsigned hidden_buffer=1; /* The DPI driver starts on buffer 0. */
static bool video_visible;
static bool ready;
static int width,height;
static cp_touch touch;
static uint16_t scale_x_q4,scale_y_q4;
static tab5_touch_sink sink;
static void *sink_context;
/* Local settings page, opened from the CarPlay settings icon (requestUI).
 * While it is open, video is not drawn and touches stay on the receiver. */
#define SETTINGS_NAMESPACE "tab5_ui"
#define VOLUME_DEFAULT 30
#define BRIGHTNESS_DEFAULT 40
#define BRIGHTNESS_MIN 10
static lv_obj_t *settings,*volume_value,*brightness_value;
#if CONFIG_BOARD_M5STACK_COREP4X
static lv_obj_t *setting_pages[4];
static void settings_tab(lv_event_t *event)
{
    const unsigned selected=(unsigned)(uintptr_t)lv_event_get_user_data(event);
    for(unsigned i=0;i<4;++i) {
        if(i==selected) lv_obj_remove_flag(setting_pages[i],LV_OBJ_FLAG_HIDDEN);
        else lv_obj_add_flag(setting_pages[i],LV_OBJ_FLAG_HIDDEN);
    }
}
#endif
static bool settings_open;
/* The BSP keeps its panel handle private; bsp_display_start() is its only caller. */
lv_display_t *__real_lvgl_port_add_disp_dsi(const lvgl_port_display_cfg_t *,const lvgl_port_display_dsi_cfg_t *);
lv_display_t *__wrap_lvgl_port_add_disp_dsi(const lvgl_port_display_cfg_t *config,const lvgl_port_display_dsi_cfg_t *dsi)
{
    panel=config->panel_handle;
    return __real_lvgl_port_add_disp_dsi(config,dsi);
}
static void deliver(cp_touch_event event) { if(event.kind!=CP_TOUCH_NONE && sink) sink(event,sink_context); }
static int load_setting(const char *key,int fallback,int low,int high)
{
    nvs_handle_t h; uint8_t value;
    if(nvs_open(SETTINGS_NAMESPACE,NVS_READONLY,&h)!=ESP_OK) return fallback;
    esp_err_t e=nvs_get_u8(h,key,&value); nvs_close(h);
    return e==ESP_OK && value>=low && value<=high ? value : fallback;
}
static void save_setting(const char *key,int value)
{
    nvs_handle_t h;
    if(nvs_open(SETTINGS_NAMESPACE,NVS_READWRITE,&h)!=ESP_OK) return;
    if(nvs_set_u8(h,key,(uint8_t)value)==ESP_OK) nvs_commit(h);
    nvs_close(h);
    ESP_LOGI("SETTINGS","saved %s=%d",key,value);
}
static void touch_callback(lv_event_t *event)
{
    lv_indev_t *input=lv_indev_active(); if(!input) return;
    lv_point_t p; lv_indev_get_point(input,&p);
    lv_event_code_t code=lv_event_get_code(event);
    if(settings_open || pair_dialog_open || pair_busy || !video_visible) return;
    if(code==LV_EVENT_RELEASED || code==LV_EVENT_PRESS_LOST) deliver(cp_touch_cancel(&touch));
    else if(code==LV_EVENT_PRESSED || code==LV_EVENT_PRESSING)
        deliver(cp_touch_update(&touch,true,p.x,p.y));
}
static lv_obj_t *label(lv_obj_t *screen,const char *text,int y,uint32_t color)
{
    lv_obj_t *obj=lv_label_create(screen); lv_label_set_text(obj,text);
    lv_obj_set_width(obj,width-2*margin); lv_obj_set_pos(obj,margin,y);
    lv_obj_set_style_text_color(obj,lv_color_hex(color),0);
    lv_obj_set_style_text_font(obj,UI_FONT,0);
    lv_label_set_long_mode(obj,LV_LABEL_LONG_WRAP); return obj;
}
static bool pair_entry_enabled(void)
{
    return !pair_busy && (ui_stage==CP_DETACHED || ui_stage==CP_TRUST_PENDING ||
           ui_stage==CP_FAILED || ui_stage==CP_BACKOFF);
}
static void pair_close(void)
{
    pair_dialog_open=false;
    lv_obj_add_flag(pair_overlay,LV_OBJ_FLAG_HIDDEN);
}
/* LVGL callbacks only submit a request. Flash work is owned by usb_probe. */
static void pair_refresh(void)
{
    if(!pair_button) return;
    const bool hidden=ui_stage==CP_STREAMING || settings_open;
    if(hidden) { lv_obj_add_flag(pair_button,LV_OBJ_FLAG_HIDDEN); pair_close(); }
    else lv_obj_remove_flag(pair_button,LV_OBJ_FLAG_HIDDEN);
    if(pair_entry_enabled()) lv_obj_remove_state(pair_button,LV_STATE_DISABLED);
    else lv_obj_add_state(pair_button,LV_STATE_DISABLED);
    if(!pair_dialog_open) return;
    const bool can_clear=tab5_pair_reset_ready() && pair_entry_enabled();
    if(can_clear) {
        lv_obj_remove_state(pair_confirm,LV_STATE_DISABLED);
        lv_label_set_text(pair_condition,"Ready to clear. Your other settings are kept.");
        lv_obj_set_style_text_color(pair_condition,lv_color_hex(UI_MUTED),0);
        pair_wait_at=0;
    } else {
        lv_obj_add_state(pair_confirm,LV_STATE_DISABLED);
        const bool closing=ui_stage==CP_DRAINING || ui_stage==CP_DETACHED;
        if(closing && !pair_wait_at) pair_wait_at=esp_timer_get_time();
        if(!closing) pair_wait_at=0;
        const bool stuck=pair_wait_at && esp_timer_get_time()-pair_wait_at>15000000;
        lv_label_set_text(pair_condition,stuck?"Connection not closed. Restart the receiver and try again.":
                          closing?"Finishing the connection. Please wait...":
                          "Unplug your iPhone first.");
        lv_obj_set_style_text_color(pair_condition,lv_color_hex(UI_ERROR),0);
    }
}
static void pair_event(lv_event_t *event)
{
    const intptr_t action=(intptr_t)lv_event_get_user_data(event);
    if(action==0) {
        if(pair_busy) return;
        ESP_LOGI("PAIR_RESET","confirmation cancelled");
        pair_close();
    } else if(action==1) {
        if(!pair_entry_enabled()) return;
        deliver(cp_touch_cancel(&touch));
        pair_dialog_open=true; pair_wait_at=0;
        lv_obj_remove_flag(pair_overlay,LV_OBJ_FLAG_HIDDEN);
        lv_obj_move_foreground(pair_overlay);
        pair_refresh();
        ESP_LOGI("PAIR_RESET","confirmation opened");
    } else {
        if(!pair_dialog_open || !pair_entry_enabled() || !tab5_pair_reset_request()) { pair_refresh(); return; }
        pair_busy=true; pair_started_at=esp_timer_get_time();
        pair_close();
        lv_label_set_text(title,"Clearing pairing...");
        lv_label_set_text(detail,"Please wait before connecting your iPhone.");
        lv_obj_set_style_text_color(detail,lv_color_hex(UI_MUTED),0);
        ESP_LOGI("PAIR_RESET","confirmed by user");
        pair_refresh();
    }
}
static lv_obj_t *pair_action(lv_obj_t *parent,const char *text,int action,bool danger)
{
    lv_obj_t *button=lv_button_create(parent);
    lv_obj_remove_style_all(button);
    lv_obj_set_size(button,compact?188:224,compact?56:64);
    lv_obj_set_style_radius(button,8,0);
    lv_obj_set_style_bg_color(button,lv_color_hex(danger?UI_ERROR:UI_BG),0);
    lv_obj_set_style_bg_opa(button,LV_OPA_COVER,0);
    lv_obj_set_style_bg_opa(button,LV_OPA_80,LV_STATE_PRESSED);
    lv_obj_set_style_border_width(button,1,0);
    lv_obj_set_style_border_color(button,lv_color_hex(danger?UI_ERROR:UI_MUTED),0);
    lv_obj_set_style_shadow_width(button,0,0);
    lv_obj_set_style_opa(button,LV_OPA_40,LV_STATE_DISABLED);
    lv_obj_t *caption=lv_label_create(button);
    lv_label_set_text(caption,text);
    lv_obj_set_style_text_font(caption,UI_FONT,0);
    lv_obj_set_style_text_color(caption,lv_color_hex(danger?UI_BG:UI_TEXT),0);
    lv_obj_center(caption);
    lv_obj_add_event_cb(button,pair_event,LV_EVENT_CLICKED,(void *)(intptr_t)action);
    return button;
}
static void build_pairing(lv_obj_t *screen)
{
    pair_button=pair_action(screen,"Clear pairing",1,false);
    lv_obj_align(pair_button,LV_ALIGN_BOTTOM_RIGHT,-margin,-margin);
    pair_overlay=lv_obj_create(screen);
    lv_obj_remove_style_all(pair_overlay);
    lv_obj_set_size(pair_overlay,width,height);
    lv_obj_set_style_bg_color(pair_overlay,lv_color_hex(UI_BG),0);
    lv_obj_set_style_bg_opa(pair_overlay,LV_OPA_80,0);
    lv_obj_remove_flag(pair_overlay,LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(pair_overlay,LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(pair_overlay,pair_event,LV_EVENT_CLICKED,(void *)0);
    lv_obj_t *dialog=lv_obj_create(pair_overlay);
    lv_obj_set_size(dialog,compact?width-32:width-192,432); lv_obj_center(dialog);
    lv_obj_set_style_pad_all(dialog,compact?16:32,0);
    lv_obj_set_style_radius(dialog,12,0);
    lv_obj_set_style_bg_color(dialog,lv_color_hex(UI_BG),0);
    lv_obj_set_style_border_color(dialog,lv_color_hex(UI_MUTED),0);
    lv_obj_remove_flag(dialog,LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(dialog,LV_OBJ_FLAG_EVENT_BUBBLE);
    lv_obj_t *heading=lv_label_create(dialog);
    lv_label_set_text(heading,"Clear phone pairing?");
    lv_obj_set_style_text_font(heading,UI_HEADING_FONT,0);
    lv_obj_set_style_text_color(heading,lv_color_hex(UI_TEXT),0);
    lv_obj_t *body=lv_label_create(dialog);
    lv_obj_set_width(body,lv_pct(100)); lv_obj_set_pos(body,0,compact?56:64);
    lv_label_set_text(body,"Remove saved phone trust records.\nTrust this receiver again on your iPhone.\nVolume and brightness are kept.");
    lv_obj_set_style_text_font(body,UI_FONT,0);
    lv_obj_set_style_text_color(body,lv_color_hex(UI_MUTED),0);
    pair_condition=lv_label_create(dialog);
    lv_obj_set_width(pair_condition,lv_pct(100)); lv_obj_set_pos(pair_condition,0,200);
    lv_obj_set_style_text_font(pair_condition,UI_FONT,0);
    lv_obj_t *cancel=pair_action(dialog,"Cancel",0,false);
    lv_obj_align(cancel,LV_ALIGN_BOTTOM_RIGHT,compact?-204:-248,0);
    pair_confirm=pair_action(dialog,"Clear pairing",2,true);
    lv_obj_align(pair_confirm,LV_ALIGN_BOTTOM_RIGHT,0,0);
    pair_close(); pair_refresh();
}
static void pairing_timer(lv_timer_t *timer)
{
    (void)timer;
    const tab5_pair_reset_state state=tab5_pair_reset_status();
    if(pair_busy && state!=TAB5_PAIR_REQUESTED && state!=TAB5_PAIR_CLEARING) {
        pair_busy=false;
        /* If a newly inserted phone has started, its status takes precedence. */
        if(ui_stage==CP_DETACHED) {
            const bool ok=state==TAB5_PAIR_CLEARED || state==TAB5_PAIR_EMPTY;
            lv_label_set_text(title,state==TAB5_PAIR_CLEARED?"Pairing cleared":state==TAB5_PAIR_EMPTY?
                              "No saved phone pairing":state==TAB5_PAIR_BLOCKED?"Pairing not cleared":"Couldn't clear pairing");
            lv_label_set_text(detail,ok?"Connect an unlocked iPhone and confirm Trust.":
                              state==TAB5_PAIR_BLOCKED?"Unplug your iPhone, then try again.":"Please try Clear pairing again.");
            lv_obj_set_style_text_color(detail,lv_color_hex(ok?UI_MUTED:UI_ERROR),0);
        }
    }
    if(pair_busy && esp_timer_get_time()-pair_started_at>5000000)
        lv_label_set_text(detail,"Clearing is taking longer. Please wait...");
    pair_refresh();
}
/* The LVGL lock is held for every function below (LVGL callbacks and timers). */
static void show_percent(lv_obj_t *value_label,int percent)
{
    char text[8]; snprintf(text,sizeof(text),"%d%%",percent); lv_label_set_text(value_label,text);
}
static void slider_event(lv_event_t *event)
{
    lv_obj_t *slider=lv_event_get_target(event);
    const bool is_volume=lv_event_get_user_data(event)!=NULL;
    const int value=lv_slider_get_value(slider);
    const lv_event_code_t code=lv_event_get_code(event);
    if(code==LV_EVENT_VALUE_CHANGED) {
        if(is_volume) { tab5_audio_set_volume(value); show_percent(volume_value,value); }
        else { bsp_display_brightness_set(value); show_percent(brightness_value,value); }
    } else if(code==LV_EVENT_RELEASED) {
        save_setting(is_volume?"volume":"brightness",value);   /* flash once per drag */
    }
}
static void leave_video(void);
static void close_settings(void)
{
    if(!settings_open) return;
#if CONFIG_BOARD_M5STACK_COREP4X
    stackchan_ui_close_test();
#endif
    settings_open=false;
    lv_obj_add_flag(settings,LV_OBJ_FLAG_HIDDEN);
    /* CarPlay sends frames only when its screen changes; ask for a full one so
     * the video comes back at once. The next frame re-enters video mode. */
    airplay_control_port_request_main_screen_keyframe();
    ESP_LOGI("SETTINGS","closed");
}
static void back_event(lv_event_t *event)
{
    if(lv_event_get_code(event)==LV_EVENT_CLICKED) close_settings();
}
static void open_settings(void)
{
    if(settings_open) return;
    deliver(cp_touch_cancel(&touch));
    settings_open=true;
    leave_video();
    lv_obj_remove_flag(settings,LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(settings);
    lv_obj_invalidate(lv_screen_active());
    ESP_LOGI("SETTINGS","opened from CarPlay");
}
#if CONFIG_COREP4X_WIRELESS_CARPLAY
static void bt_pair_decision(lv_event_t *event)
{
    if(lv_event_get_code(event)==LV_EVENT_CLICKED)
        corep4x_bt_confirm(lv_event_get_user_data(event)!=NULL);
}
static void bt_pair_refresh(void)
{
    corep4x_bt_status status; corep4x_bt_get_status(&status);
    if(!status.pairing_pending) {
        if(bt_overlay) lv_obj_add_flag(bt_overlay,LV_OBJ_FLAG_HIDDEN);
        if(bt_dialog_open) airplay_control_port_request_main_screen_keyframe();
        bt_dialog_open=false; return;
    }
    if(!bt_overlay) {
        bt_overlay=lv_obj_create(lv_screen_active());
        lv_obj_set_size(bt_overlay,width,height); lv_obj_set_pos(bt_overlay,0,0);
        lv_obj_set_style_bg_color(bt_overlay,lv_color_hex(UI_BG),0);
        lv_obj_set_style_pad_all(bt_overlay,32,0);
        lv_obj_t *caption=lv_label_create(bt_overlay);
        lv_label_set_text(caption,"Pair iPhone"); lv_obj_set_style_text_font(caption,UI_HEADING_FONT,0);
        lv_obj_align(caption,LV_ALIGN_TOP_MID,0,12);
        lv_obj_t *explanation=lv_label_create(bt_overlay);
        lv_label_set_text(explanation,"Confirm the same number\non your iPhone.");
        lv_obj_set_style_text_font(explanation,UI_FONT,0); lv_obj_align(explanation,LV_ALIGN_TOP_MID,0,86);
        bt_pair_number=lv_label_create(bt_overlay); lv_obj_set_style_text_font(bt_pair_number,UI_HEADING_FONT,0);
        lv_obj_align(bt_pair_number,LV_ALIGN_CENTER,0,0);
        for(unsigned i=0;i<2;++i) {
            lv_obj_t *button=lv_button_create(bt_overlay); lv_obj_set_size(button,168,64);
            lv_obj_align(button,i?LV_ALIGN_BOTTOM_RIGHT:LV_ALIGN_BOTTOM_LEFT,0,-16);
            lv_obj_add_event_cb(button,bt_pair_decision,LV_EVENT_CLICKED,i?(void *)1:NULL);
            lv_obj_t *label=lv_label_create(button); lv_label_set_text(label,i?"Pair":"Cancel");
            lv_obj_set_style_text_font(label,UI_FONT,0); lv_obj_center(label);
        }
    }
    if(!bt_dialog_open || bt_number_shown!=status.pairing_number) {
        char number[8]; snprintf(number,sizeof(number),"%06lu",(unsigned long)status.pairing_number);
        lv_label_set_text(bt_pair_number,number); bt_number_shown=status.pairing_number;
        ESP_LOGI("BT_PAIR","Compare %s on iPhone and CoreP4X, then tap Pair",number);
    }
    bt_dialog_open=true; leave_video(); lv_obj_remove_flag(bt_overlay,LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(bt_overlay);
}
#endif
static void settings_timer(lv_timer_t *timer)
{
    (void)timer;
    if(airplay_host_ui_take()) open_settings();
#if CONFIG_COREP4X_WIRELESS_CARPLAY
    bt_pair_refresh();
#endif
#if CONFIG_BOARD_M5STACK_COREP4X
    if(settings_open) stackchan_ui_refresh();
#endif
}
static lv_obj_t *settings_row(lv_obj_t *parent,const char *name,int y,int value,int low,lv_obj_t **value_label,bool is_volume)
{
    lv_obj_t *caption=lv_label_create(parent); lv_label_set_text(caption,name);
    lv_obj_set_style_text_color(caption,lv_color_hex(UI_TEXT),0);
    lv_obj_set_style_text_font(caption,UI_FONT,0);
    lv_obj_set_pos(caption,compact?32:96,y);
    *value_label=lv_label_create(parent);
    lv_obj_set_style_text_color(*value_label,lv_color_hex(UI_MUTED),0);
    lv_obj_set_style_text_font(*value_label,UI_FONT,0);
    lv_obj_align(*value_label,LV_ALIGN_TOP_RIGHT,compact?-32:-96,y);
    show_percent(*value_label,value);
    lv_obj_t *slider=lv_slider_create(parent);
    lv_slider_set_range(slider,low,100); lv_slider_set_value(slider,value,LV_ANIM_OFF);
    const int inset=compact?32:96;
    lv_obj_set_size(slider,width-2*inset-48,24); lv_obj_set_pos(slider,inset+24,y+64);
    lv_obj_set_ext_click_area(slider,32);
    lv_obj_set_style_bg_color(slider,lv_color_hex(UI_ACCENT),LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(slider,lv_color_hex(UI_ACCENT),LV_PART_KNOB);
    lv_obj_set_style_pad_all(slider,12,LV_PART_KNOB);
    lv_obj_add_event_cb(slider,slider_event,LV_EVENT_VALUE_CHANGED,is_volume?(void *)1:NULL);
    lv_obj_add_event_cb(slider,slider_event,LV_EVENT_RELEASED,is_volume?(void *)1:NULL);
    return slider;
}
#if CONFIG_BOARD_M5STACK_COREP4X
static void local_settings_event(lv_event_t *event) { (void)event; open_settings(); }
static lv_obj_t *video_resolution,*video_scale,*video_save_status;
static void video_restart(lv_timer_t *timer)
{
    (void)timer; esp_restart();
}
static void video_save(lv_event_t *event)
{
    const unsigned resolution=lv_dropdown_get_selected(video_resolution),scale=lv_dropdown_get_selected(video_scale);
    const esp_err_t e=corep4x_display_save(resolution,scale);
    if(e!=ESP_OK) {
        lv_label_set_text(video_save_status,"Couldn't save. Please try again.");
        return;
    }
    if(!lv_event_get_user_data(event)) {
        lv_label_set_text(video_save_status,"Saved. Applies after receiver restart.");
        return;
    }
    (void)stackchan_set_mode(SC_STOP);
    lv_timer_t *restart=lv_timer_create(video_restart,500,NULL);
    if(!restart) { lv_label_set_text(video_save_status,"Saved. Restart the receiver to apply.");return; }
    lv_timer_set_repeat_count(restart,1);
    lv_obj_add_state(lv_event_get_target(event),LV_STATE_DISABLED);
    lv_label_set_text(video_save_status,"Saved. Restarting receiver...");
}
static lv_obj_t *video_label(lv_obj_t *parent,const char *text,int y)
{
    lv_obj_t *caption=lv_label_create(parent); lv_label_set_text(caption,text);
    lv_obj_set_pos(caption,24,y); lv_obj_set_width(caption,width-48);
    lv_obj_set_style_text_font(caption,UI_FONT,0);
    lv_obj_set_style_text_color(caption,lv_color_hex(UI_TEXT),0);
    return caption;
}
static lv_obj_t *video_dropdown(lv_obj_t *parent,const char *options,int y,unsigned selected)
{
    lv_obj_t *dropdown=lv_dropdown_create(parent);lv_dropdown_set_options(dropdown,options);
    lv_obj_set_pos(dropdown,24,y);lv_obj_set_size(dropdown,width-48,44);
    lv_obj_set_style_text_font(dropdown,UI_FONT,0);lv_dropdown_set_selected(dropdown,selected);
    return dropdown;
}
static void build_video_settings(lv_obj_t *parent)
{
    lv_obj_remove_flag(parent,LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t *caption=video_label(parent,"",0);
    lv_label_set_text_fmt(caption,"Resolution (active: %s)",carplay_video_profile_current()->label);
    video_resolution=video_dropdown(parent,"320 x 320 - smooth\n400 x 400 - trial\n480 x 480 - trial",28,
                                    corep4x_display_pending_profile_index());
    video_label(parent,"Layout size request (trial)",80);
    video_scale=video_dropdown(parent,"Normal\nLarger (iPhone dependent)\nLargest (iPhone dependent)",108,
                              corep4x_display_pending_scale_index());
    static const char *scales[]={"normal","large","extra large"};
    video_save_status=video_label(parent,"",160);
    lv_label_set_text_fmt(video_save_status,"Saved size: %s\niPhone may ignore size requests.",scales[corep4x_display_scale_index()]);
    for(unsigned i=0;i<2;++i) {
        lv_obj_t *action=lv_button_create(parent);lv_obj_set_pos(action,24+(int)i*220,216);lv_obj_set_size(action,212,48);
        lv_obj_set_style_bg_color(action,lv_color_hex(i?UI_ACCENT:0x24413e),0);
        lv_obj_t *caption=lv_label_create(action);lv_label_set_text(caption,i?"Save & restart":"Save");
        lv_obj_set_style_text_font(caption,UI_FONT,0);lv_obj_center(caption);
        if(i) lv_obj_set_style_text_color(caption,lv_color_hex(UI_BG),0);
        lv_obj_add_event_cb(action,video_save,LV_EVENT_CLICKED,(void *)(uintptr_t)i);
    }
}
#endif
static void build_settings(lv_obj_t *screen,int volume,int brightness)
{
    settings=lv_obj_create(screen);
    lv_obj_remove_style_all(settings);
    lv_obj_set_size(settings,width,height); lv_obj_set_pos(settings,0,0);
    lv_obj_set_style_bg_color(settings,lv_color_hex(UI_BG),0);
    lv_obj_set_style_bg_opa(settings,LV_OPA_COVER,0);
    lv_obj_add_flag(settings,LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(settings,LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t *heading=lv_label_create(settings); lv_label_set_text(heading,BSP_SETTINGS_TITLE);
    lv_obj_set_style_text_color(heading,lv_color_hex(UI_ACCENT),0);
    lv_obj_set_style_text_font(heading,UI_HEADING_FONT,0);
    lv_obj_set_pos(heading,compact?24:64,24);
#if CONFIG_BOARD_M5STACK_COREP4X
    const char *tabs[]={"Device","Body","Wi-Fi","Video"};
    for(unsigned i=0;i<4;++i) {
        lv_obj_t *tab=lv_button_create(settings);
        lv_obj_set_pos(tab,12+(int)i*116,64); lv_obj_set_size(tab,108,40);
        lv_obj_set_style_bg_color(tab,lv_color_hex(0x24413e),0);
        lv_obj_t *caption=lv_label_create(tab); lv_label_set_text(caption,tabs[i]);
        lv_obj_set_style_text_font(caption,UI_FONT,0); lv_obj_center(caption);
        lv_obj_add_event_cb(tab,settings_tab,LV_EVENT_CLICKED,(void *)(uintptr_t)i);
        setting_pages[i]=lv_obj_create(settings);
        lv_obj_remove_style_all(setting_pages[i]);
        lv_obj_set_pos(setting_pages[i],0,112); lv_obj_set_size(setting_pages[i],width,264);
        if(i) lv_obj_add_flag(setting_pages[i],LV_OBJ_FLAG_HIDDEN);
    }
    lv_obj_remove_flag(setting_pages[0],LV_OBJ_FLAG_SCROLLABLE);
    settings_row(setting_pages[0],"Volume",0,volume,0,&volume_value,true);
    settings_row(setting_pages[0],"Brightness",124,brightness,BRIGHTNESS_MIN,&brightness_value,false);
    stackchan_ui_body(setting_pages[1],width);
    stackchan_ui_network(setting_pages[2],width);
    build_video_settings(setting_pages[3]);
#else
    settings_row(settings,"Volume",104,volume,0,&volume_value,true);
    settings_row(settings,"Brightness",228,brightness,BRIGHTNESS_MIN,&brightness_value,false);
#endif
    lv_obj_t *back=lv_button_create(settings);
    lv_obj_set_size(back,360,64); lv_obj_align(back,LV_ALIGN_BOTTOM_MID,0,-24);
    lv_obj_set_style_bg_color(back,lv_color_hex(UI_ACCENT),0);
    lv_obj_t *text=lv_label_create(back); lv_label_set_text(text,LV_SYMBOL_LEFT "  Back to CarPlay");
    lv_obj_set_style_text_color(text,lv_color_hex(UI_BG),0);
    lv_obj_set_style_text_font(text,UI_FONT,0);
    lv_obj_center(text);
    lv_obj_add_event_cb(back,back_event,LV_EVENT_CLICKED,NULL);
    lv_obj_add_flag(settings,LV_OBJ_FLAG_HIDDEN);
}
esp_err_t tab5_ui_init(void)
{
    if(ready) return ESP_OK;
    /* Video bypasses LVGL, so the status screens can draw from PSRAM. Internal
     * memory is worth more as L2 cache for the decoder. */
    const bsp_display_cfg_t config={
        .lvgl_port_cfg=ESP_LVGL_PORT_INIT_CONFIG(),
        .buffer_size=BSP_LCD_H_RES*CONFIG_BSP_LCD_DRAW_BUF_HEIGHT,
        .double_buffer=0,
        .flags={.buff_dma=false,.buff_spiram=true,.sw_rotate=true},
    };
    display=bsp_display_start_with_config(&config); if(!display) return ESP_FAIL;
    ppa_client_config_t client={.oper_type=PPA_OPERATION_SRM};
    esp_err_t e=panel?esp_lcd_dpi_panel_get_frame_buffer(panel,2,&framebuffers[0],&framebuffers[1]):ESP_ERR_INVALID_STATE;
    if(e==ESP_OK) e=ppa_register_client(&client,&scaler);
    if(e!=ESP_OK) return e;
    if(!bsp_display_lock(1000)) return ESP_ERR_TIMEOUT;
    bsp_display_rotate(display,(lv_display_rotation_t)(BSP_LCD_ROTATION_DEGREES/90));
    /* CarPlay scrolling follows the touch reports, so read faster than LVGL's 33 ms. */
    lv_indev_t *input=bsp_display_get_input_dev();
    if(input && lv_indev_get_read_timer(input)) lv_timer_set_period(lv_indev_get_read_timer(input),TOUCH_READ_MS);
    width=lv_display_get_horizontal_resolution(display); height=lv_display_get_vertical_resolution(display);
    compact=width<640; margin=compact?24:48;
    lv_obj_t *screen=lv_screen_active();
    lv_obj_set_style_bg_color(screen,lv_color_hex(UI_BG),0);
    brand=label(screen,BSP_CARPLAY_NAME,compact?24:32,UI_ACCENT);
    title=label(screen,"Connect your iPhone",compact?120:height/2-64,UI_TEXT);
    lv_obj_set_style_text_font(title,UI_HEADING_FONT,0);
    detail=label(screen,"Connect an unlocked iPhone via the powered USB host port.",compact?180:height/2,UI_MUTED);
    mode=label(screen,"",height-64,UI_MUTED);
    lv_label_set_text_fmt(mode,"v%s",esp_app_get_description()->version);
    lv_obj_set_style_bg_color(mode,lv_color_hex(UI_BG),0);
    lv_obj_set_style_bg_opa(mode,LV_OPA_COVER,0);
    lv_obj_set_style_pad_all(mode,8,0);
    lv_obj_set_width(mode,compact?width-280:width-400);
    lv_obj_add_flag(screen,LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(screen,touch_callback,LV_EVENT_ALL,NULL);
    /* NVS is shared with pairing; initializing twice is harmless and never erases. */
    (void)nvs_flash_init();
    const int volume=load_setting("volume",VOLUME_DEFAULT,0,100);
    const int brightness=load_setting("brightness",BRIGHTNESS_DEFAULT,BRIGHTNESS_MIN,100);
    tab5_audio_set_volume(volume);
    build_settings(screen,volume,brightness);
    build_pairing(screen);
#if CONFIG_BOARD_M5STACK_COREP4X
    lv_obj_t *local_settings=lv_button_create(screen); local_settings_button=local_settings;
    lv_obj_set_size(local_settings,188,56); lv_obj_set_pos(local_settings,24,328);
    lv_obj_set_style_bg_color(local_settings,lv_color_hex(0x24413e),0);
    lv_obj_t *local_caption=lv_label_create(local_settings); lv_label_set_text(local_caption,"Device settings");
    lv_obj_set_style_text_font(local_caption,UI_FONT,0); lv_obj_center(local_caption);
    lv_obj_add_event_cb(local_settings,local_settings_event,LV_EVENT_CLICKED,NULL);
#endif
    lv_timer_create(settings_timer,100,NULL);
    lv_timer_create(pairing_timer,100,NULL);
    ESP_LOGI("SETTINGS","volume=%d brightness=%d",volume,brightness);
    ready=true;
    bsp_display_unlock(); return bsp_display_brightness_set(brightness);
}
void tab5_ui_touch_sink(tab5_touch_sink callback,void *context)
{
    if(!ready || !bsp_display_lock(1000)) return;
    deliver(cp_touch_cancel(&touch)); sink=callback; sink_context=context;
    bsp_display_unlock();
}
/* The LVGL lock is held; the next render repaints the whole screen. */
static void leave_video(void)
{
    if(!video_visible) return;
    video_visible=false;
    lv_display_enable_invalidation(display,true);
    lv_obj_remove_flag(title,LV_OBJ_FLAG_HIDDEN); lv_obj_remove_flag(detail,LV_OBJ_FLAG_HIDDEN);
    lv_obj_remove_flag(mode,LV_OBJ_FLAG_HIDDEN);
    lv_obj_invalidate(lv_screen_active());
}
/* The LVGL lock is held. Finish LVGL's pending work first, so that it cannot
 * overwrite video later. */
static void enter_video(void)
{
    if(video_visible) return;
    pair_close(); lv_obj_add_flag(pair_button,LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(title,LV_OBJ_FLAG_HIDDEN); lv_obj_add_flag(detail,LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(mode,LV_OBJ_FLAG_HIDDEN);
    lv_refr_now(display);
    lv_display_enable_invalidation(display,false);
    video_visible=true;
}
static void clear_framebuffers(void)
{
    const size_t size=(size_t)width*height*BSP_LCD_BYTES_PER_PIXEL;
    for(unsigned i=0;i<2;++i) {
        memset(framebuffers[i],0,size);
        esp_cache_msync(framebuffers[i],size,ESP_CACHE_MSYNC_FLAG_DIR_C2M|ESP_CACHE_MSYNC_FLAG_UNALIGNED);
    }
}
void tab5_ui_status(cp_stage stage,cp_error error)
{
    if(!ready || !bsp_display_lock(1000)) return;
    ui_stage=stage;
    const char *hint="Preparing the connection.";
    switch(stage) {
    case CP_DETACHED: hint="Connect an unlocked iPhone via the powered USB host port."; break;
    case CP_TRUST_PENDING: hint="Confirm Trust on your iPhone when prompted."; break;
    case CP_LOCKDOWN: hint="Phone paired. Preparing CarPlay authentication."; break;
    case CP_AUTHENTICATING: hint="Checking accessory authentication."; break;
    case CP_BACKOFF: hint="The connection will retry shortly."; break;
    case CP_DRAINING: hint="Closing the current connection."; break;
    case CP_STREAMING: hint="Connected"; break;
    default: break;
    }
    if(error==CP_ERR_AUTH_MISSING) hint="CarPlay authentication material is required.";
    else if(error==CP_ERR_AUTH_REJECTED) hint="Accessory authentication was rejected.";
    else if(error==CP_ERR_TIMEOUT) hint="The connection timed out.";
    else if(error==CP_ERR_IO) hint="The connection was interrupted.";
    else if(error==CP_ERR_STORAGE) hint="Clear old pairing, then reconnect your iPhone.";
    else if(error==CP_ERR_PROFILE) hint="Phone USB network profile needs configuration.";
    lv_label_set_text(title,error==CP_ERR_STORAGE?"Couldn't save phone pairing":
                      stage==CP_DETACHED?"Connect your iPhone":cp_stage_name(stage)); lv_label_set_text(detail,hint);
    lv_obj_set_style_text_color(detail,lv_color_hex(error?UI_ERROR:UI_MUTED),0);

    if(local_settings_button) {
        if(stage==CP_STREAMING) lv_obj_add_flag(local_settings_button,LV_OBJ_FLAG_HIDDEN);
        else lv_obj_remove_flag(local_settings_button,LV_OBJ_FLAG_HIDDEN);
    }
    if(stage==CP_STREAMING) lv_obj_add_flag(brand,LV_OBJ_FLAG_HIDDEN);
    else lv_obj_remove_flag(brand,LV_OBJ_FLAG_HIDDEN);
    if(stage!=CP_STREAMING) {
        deliver(cp_touch_cancel(&touch)); memset(&touch,0,sizeof(touch));
        if(settings_open) {
#if CONFIG_BOARD_M5STACK_COREP4X
            stackchan_ui_close_test();
#endif
            settings_open=false; lv_obj_add_flag(settings,LV_OBJ_FLAG_HIDDEN);
        }
        leave_video();
    }
    pair_refresh();
    bsp_display_unlock();
}
bool tab5_ui_frame(const uint8_t *data,unsigned frame_width,unsigned frame_height)
{
    if(!ready || !data || !bsp_display_lock(1000)) return false;
    const bool resized=frame_width!=touch.video_width || frame_height!=touch.video_height;
    if(resized) {
        deliver(cp_touch_cancel(&touch));
        const carplay_video_profile_t *profile=carplay_video_profile_current();
        if(!cp_touch_configure_ppa(&touch,width,height,frame_width,frame_height,profile->aspect_width,profile->aspect_height,&scale_x_q4,&scale_y_q4)) { bsp_display_unlock(); return false; }
    }
    if(settings_open || pair_dialog_open || pair_busy
#if CONFIG_COREP4X_WIRELESS_CARPLAY
        || bt_dialog_open
#endif
    ) { bsp_display_unlock(); return true; }
    const bool entering=!video_visible;
    enter_video();
    const cp_touch area=touch;
    const uint16_t sx=scale_x_q4,sy=scale_y_q4;
    bsp_display_unlock();
    if(entering || resized) clear_framebuffers();
    /* Sila rotates landscape into the portrait panel; CoreP4X rotates 180 degrees for the StackChan mounting.
     * The coefficients match BT.601 limited range, the decoder's output so far. */
    const ppa_srm_oper_config_t operation={
        .in={.buffer=data,.pic_w=frame_width,.pic_h=frame_height,.block_w=frame_width,.block_h=frame_height,
             .srm_cm=PPA_SRM_COLOR_MODE_YUV420,.yuv_range=PPA_COLOR_RANGE_LIMIT,.yuv_std=PPA_COLOR_CONV_STD_RGB_YUV_BT601},
        .out={.buffer=framebuffers[hidden_buffer],.buffer_size=(size_t)width*height*BSP_LCD_BYTES_PER_PIXEL,.pic_w=BSP_LCD_H_RES,.pic_h=BSP_LCD_V_RES,
#if BSP_LCD_ROTATION_DEGREES == 90
              .block_offset_x=(uint32_t)area.y,.block_offset_y=(uint32_t)(width-area.x-area.width),
#elif BSP_LCD_ROTATION_DEGREES == 180
              .block_offset_x=(uint32_t)(width-area.x-area.width),.block_offset_y=(uint32_t)(height-area.y-area.height),
#else
              .block_offset_x=(uint32_t)area.x,.block_offset_y=(uint32_t)area.y,
#endif
              .srm_cm=PPA_SRM_COLOR_MODE_RGB888},
#if BSP_LCD_ROTATION_DEGREES == 90
        .rotation_angle=PPA_SRM_ROTATION_ANGLE_90,
#elif BSP_LCD_ROTATION_DEGREES == 180
        .rotation_angle=PPA_SRM_ROTATION_ANGLE_180,
#else
        .rotation_angle=PPA_SRM_ROTATION_ANGLE_0,
#endif
        .scale_x=sx/16.0f,.scale_y=sy/16.0f,
        .mode=PPA_TRANS_MODE_BLOCKING,
    };
    esp_err_t e=ppa_do_scale_rotate_mirror(scaler,&operation);
    if(e!=ESP_OK) { ESP_LOGE("VIDEO","PPA failed: %s",esp_err_to_name(e)); return false; }
    if(!bsp_display_lock(1000)) return false;
    /* A status change may have returned the screen to LVGL during the PPA pass. */
    if(video_visible) {
        e=esp_lcd_panel_draw_bitmap(panel,0,0,BSP_LCD_H_RES,BSP_LCD_V_RES,framebuffers[hidden_buffer]);
        if(e==ESP_OK) hidden_buffer^=1;
    }
    bsp_display_unlock(); return e==ESP_OK;
}
void tab5_ui_clear(void)
{
    if(!ready || !bsp_display_lock(1000)) return;
    deliver(cp_touch_cancel(&touch)); memset(&touch,0,sizeof(touch));
    leave_video();
    bsp_display_unlock();
}
