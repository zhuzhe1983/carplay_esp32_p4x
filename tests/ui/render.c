#include "app_ui.h"
#include "pairing_reset.h"
#include "bsp/board.h"
#include "carplay_video_profile.h"
#include "driver/ppa.h"
#include "esp_lcd_mipi_dsi.h"
#include "nvs.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if BSP_LCD_ROTATION_DEGREES == 90
#define SCREEN_W BSP_LCD_V_RES
#define SCREEN_H BSP_LCD_H_RES
#else
#define SCREEN_W BSP_LCD_H_RES
#define SCREEN_H BSP_LCD_V_RES
#endif
#if CONFIG_BOARD_M5STACK_COREP4X
#include "corep4x_stackchan.h"
#include "corep4x_display_options.h"
static stackchan_status body_status={.body=true,.servos=true,.touch=true,.limits={.yaw_limit=128,.pitch_min=5,.pitch_max=85,.brightness=30}};
static unsigned saved_profile,saved_scale,display_saves,restarts;
static esp_err_t display_save_error;
static unsigned motor_detects, motor_jogs, jog_axis;
static int jog_direction;
static stackchan_diagnostic test_diagnostic;
unsigned carplay_video_profile_index(void) { return 0; }
unsigned corep4x_display_scale_index(void) { return 0; }
unsigned corep4x_display_pending_scale_index(void) { return saved_scale; }
unsigned corep4x_display_pending_profile_index(void) { return saved_profile; }
esp_err_t corep4x_display_save(unsigned profile,unsigned scale) { if(display_save_error) return display_save_error;saved_profile=profile;saved_scale=scale;++display_saves;return ESP_OK; }
void esp_restart(void) { ++restarts; }
esp_err_t stackchan_set_mode(sc_mode mode) {
    body_status.mode=mode;body_status.test_state=SC_TEST_OFF;return ESP_OK;
}
esp_err_t stackchan_test_detect(void) { ++motor_detects;body_status.test_state=SC_TEST_BUSY;return ESP_OK; }
esp_err_t stackchan_test_jog(unsigned axis,int direction) { assert(body_status.test_state==SC_TEST_READY);++motor_jogs;jog_axis=axis;jog_direction=direction;body_status.test_state=SC_TEST_BUSY;return ESP_OK; }
esp_err_t stackchan_set_rgb(uint8_t r,uint8_t g,uint8_t b) { assert(r==255 || g==255 || b==255);body_status.mode=SC_RGB;return ESP_OK; }
esp_err_t stackchan_manual(int yaw,int pitch) { body_status.mode=SC_MANUAL;body_status.yaw=yaw;body_status.pitch=pitch;return ESP_OK; }
esp_err_t stackchan_set_limits(const sc_limits *limits) { body_status.limits=*limits;return ESP_OK; }
void stackchan_get_status(stackchan_status *status) { *status=body_status; }
void stackchan_get_diagnostic(stackchan_diagnostic *diagnostic) { *diagnostic=test_diagnostic; }
#endif
static uint8_t frame[SCREEN_W*SCREEN_H*3],draw[SCREEN_W*64*3];
static uint8_t panel_a[SCREEN_W*SCREEN_H*3],panel_b[SCREEN_W*SCREEN_H*3];
static lv_indev_t *input;
static lv_display_t *host_display;
static bool reset_ready,settings_requested;
static tab5_pair_reset_state reset_state;
static unsigned requests;
static int64_t clock_us;
static void flush(lv_display_t *d,const lv_area_t *area,uint8_t *p) {
    for(int y=area->y1;y<=area->y2;++y) {
        memcpy(frame+(y*SCREEN_W+area->x1)*3,p,(area->x2-area->x1+1)*3);
        p+=(area->x2-area->x1+1)*3;
    }
    lv_display_flush_ready(d);
}
static void read_input(lv_indev_t *d,lv_indev_data_t *data) { (void)d; data->state=LV_INDEV_STATE_RELEASED; }
lv_display_t *__wrap_lvgl_port_add_disp_dsi(const lvgl_port_display_cfg_t *,const lvgl_port_display_dsi_cfg_t *);
lv_display_t *__real_lvgl_port_add_disp_dsi(const lvgl_port_display_cfg_t *c,const lvgl_port_display_dsi_cfg_t *s) {
    (void)c; (void)s; return host_display;
}
lv_display_t *bsp_display_start_with_config(const bsp_display_cfg_t *cfg) {
    (void)cfg; lv_init(); host_display=lv_display_create(SCREEN_W,SCREEN_H);
    lv_display_set_color_format(host_display,LV_COLOR_FORMAT_RGB888);
    lv_display_set_buffers(host_display,draw,NULL,sizeof(draw),LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_set_flush_cb(host_display,flush);
    input=lv_indev_create(); lv_indev_set_type(input,LV_INDEV_TYPE_POINTER); lv_indev_set_read_cb(input,read_input);
    lvgl_port_display_cfg_t c={.panel_handle=(void *)1};
    return __wrap_lvgl_port_add_disp_dsi(&c,NULL);
}
lv_indev_t *bsp_display_get_input_dev(void) { return input; }
bool bsp_display_lock(int timeout) { (void)timeout; return true; }
void bsp_display_unlock(void) {}
void bsp_display_rotate(lv_display_t *d,lv_display_rotation_t rotation) { (void)d;(void)rotation; }
esp_err_t bsp_display_brightness_set(int level) { (void)level;return ESP_OK; }
esp_err_t esp_lcd_dpi_panel_get_frame_buffer(esp_lcd_panel_handle_t p,int n,void **a,void **b) {
    assert(p && n==2); *a=panel_a; *b=panel_b; return ESP_OK;
}
esp_err_t esp_lcd_panel_draw_bitmap(esp_lcd_panel_handle_t p,int x,int y,int w,int h,const void *b) {
    (void)p;(void)x;(void)y;(void)w;(void)h;(void)b;return ESP_OK;
}
esp_err_t ppa_register_client(const ppa_client_config_t *c,ppa_client_handle_t *h) { (void)c;*h=(void *)1;return ESP_OK; }
esp_err_t ppa_do_scale_rotate_mirror(ppa_client_handle_t h,const ppa_srm_oper_config_t *op) { (void)h; assert(op->out.buffer_size==sizeof(panel_a));
    assert(op->out.pic_w==BSP_LCD_H_RES && op->out.pic_h==BSP_LCD_V_RES);
    assert(op->out.srm_cm==PPA_SRM_COLOR_MODE_RGB888);
    unsigned qx=(unsigned)(op->scale_x*16),qy=(unsigned)(op->scale_y*16);
#if CONFIG_BOARD_M5STACK_COREP4X
    assert(qx==24 && qy==24);
    assert(op->rotation_angle==PPA_SRM_ROTATION_ANGLE_180);
    assert(op->out.block_offset_x==0 && op->out.block_offset_y==0);
    assert(op->in.pic_w*qx/16==480 && op->in.pic_h*qy/16==480);
#else
    assert(op->rotation_angle==PPA_SRM_ROTATION_ANGLE_90);
    assert(qx==22 && qy==30);
    assert(op->out.block_offset_x==1 && op->out.block_offset_y==29);
    assert(op->in.pic_w*qx/16==1223 && op->in.pic_h*qy/16==450);
#endif
    return ESP_OK; }
const carplay_video_profile_t *carplay_video_profile_current(void) { static const carplay_video_profile_t p={
#if CONFIG_BOARD_M5STACK_COREP4X
.width=320,.height=320,.label="320x320",.aspect_width=47,.aspect_height=47
#else
.width=890,.height=240,.label="890x240",.aspect_width=149,.aspect_height=53
#endif
};return &p; }
const char *esp_err_to_name(esp_err_t e) { (void)e;return "stub"; }
esp_err_t nvs_flash_init(void) { return ESP_OK; }
esp_err_t nvs_open(const char *ns,int mode,nvs_handle_t *h) { (void)ns;(void)mode;(void)h;return ESP_FAIL; }
esp_err_t nvs_get_u8(nvs_handle_t h,const char *key,uint8_t *v) { (void)h;(void)key;(void)v;return ESP_FAIL; }
esp_err_t nvs_set_u8(nvs_handle_t h,const char *key,uint8_t v) { (void)h;(void)key;(void)v;return ESP_OK; }
esp_err_t nvs_commit(nvs_handle_t h) { (void)h;return ESP_OK; }
void nvs_close(nvs_handle_t h) { (void)h; }
void tab5_audio_set_volume(int v) { (void)v; }
bool airplay_host_ui_take(void) { bool v=settings_requested;settings_requested=false;return v; }
void airplay_control_port_request_main_screen_keyframe(void) {}
int64_t esp_timer_get_time(void) { return clock_us; }
bool tab5_pair_reset_ready(void) { return reset_ready; }
tab5_pair_reset_state tab5_pair_reset_status(void) { return reset_state; }
bool tab5_pair_reset_request(void) {
    if(!reset_ready || reset_state==TAB5_PAIR_REQUESTED || reset_state==TAB5_PAIR_CLEARING) return false;
    ++requests;reset_state=TAB5_PAIR_REQUESTED;return true;
}
static void tick(unsigned ms) { clock_us+=(int64_t)ms*1000;lv_tick_inc(ms);lv_timer_handler(); }
static void save(const char *path) {
    lv_refr_now(NULL);
#if CONFIG_BOARD_M5STACK_COREP4X
    char corepath[128];snprintf(corepath,sizeof(corepath),"artifacts/corep4x-%s",strrchr(path,'/')+1);path=corepath;
#endif
    FILE *f=fopen(path,"wb"); assert(f);
    fprintf(f,"P6\n%d %d\n255\n",SCREEN_W,SCREEN_H);
    for(unsigned i=0;i<SCREEN_W*SCREEN_H;++i) {
        uint8_t rgb[]={frame[i*3+2],frame[i*3+1],frame[i*3]};
        fwrite(rgb,1,3,f);
    }
    fclose(f);
}
static lv_obj_t *find_text(lv_obj_t *root,const char *text) {
    if(lv_obj_check_type(root,&lv_label_class) && !strcmp(lv_label_get_text(root),text)) return root;
    for(unsigned i=0;i<lv_obj_get_child_count(root);++i) {
        lv_obj_t *r=find_text(lv_obj_get_child(root,i),text); if(r)return r;
    }
    return NULL;
}
static lv_obj_t *button(lv_obj_t *root,const char *text) {
    lv_obj_t *label=find_text(root,text);assert(label);return lv_obj_get_parent(label);
}
static void click(lv_obj_t *b) { assert(!lv_obj_has_state(b,LV_STATE_DISABLED));lv_obj_send_event(b,LV_EVENT_CLICKED,NULL);tick(120); }
int main(void) {
    assert(tab5_ui_init()==ESP_OK);tick(120);
    lv_obj_t *screen=lv_screen_active(),*entry=button(screen,"Clear pairing");
    save("artifacts/ui-disconnected.ppm");
    click(entry);
    lv_obj_t *dialog=lv_obj_get_parent(find_text(screen,"Clear phone pairing?"));
    lv_obj_t *overlay=lv_obj_get_parent(dialog),*confirm=button(dialog,"Clear pairing"),*cancel=button(dialog,"Cancel");
    assert(lv_obj_has_state(confirm,LV_STATE_DISABLED) && !requests);
    click(cancel);assert(lv_obj_has_flag(overlay,LV_OBJ_FLAG_HIDDEN) && !requests);
    tab5_ui_status(CP_TRUST_PENDING,CP_ERR_NONE);click(entry);
    save("artifacts/ui-pairing-unplug.ppm");
    assert(find_text(dialog,"Unplug your iPhone first."));
    tab5_ui_status(CP_DRAINING,CP_ERR_NONE);tick(120);
    assert(lv_obj_has_state(confirm,LV_STATE_DISABLED));
    tab5_ui_status(CP_DETACHED,CP_ERR_NONE);reset_ready=true;tick(120);
    assert(!lv_obj_has_state(confirm,LV_STATE_DISABLED));
    lv_obj_update_layout(dialog);
    lv_area_t condition_area,button_area;
    lv_obj_get_coords(find_text(dialog,"Ready to clear. Your other settings are kept."),&condition_area);
    lv_obj_get_coords(confirm,&button_area);assert(condition_area.y2<button_area.y1);
    save("artifacts/ui-pairing-confirm.ppm");
    click(confirm);assert(requests==1 && lv_obj_has_state(entry,LV_STATE_DISABLED));
    reset_state=TAB5_PAIR_CLEARING;tick(5200);
    assert(find_text(screen,"Clearing is taking longer. Please wait..."));
    save("artifacts/ui-pairing-clearing.ppm");
    reset_state=TAB5_PAIR_CLEARED;tick(120);
    assert(find_text(screen,"Pairing cleared"));save("artifacts/ui-pairing-success.ppm");
    click(entry);click(confirm);reset_state=TAB5_PAIR_CLEARED;tick(120); /* Same result twice. */
    assert(!lv_obj_has_state(entry,LV_STATE_DISABLED));
    click(entry);click(confirm);reset_state=TAB5_PAIR_FAILED;tick(120);
    assert(find_text(screen,"Couldn't clear pairing"));save("artifacts/ui-pairing-error.ppm");
    click(entry);click(confirm);reset_state=TAB5_PAIR_EMPTY;tick(120);
    assert(find_text(screen,"No saved phone pairing"));
    tab5_ui_status(CP_FAILED,CP_ERR_STORAGE);save("artifacts/ui-pairing-storage.ppm");
    assert(!lv_obj_has_state(entry,LV_STATE_DISABLED));
    tab5_ui_status(CP_AUTHENTICATING,CP_ERR_NONE);assert(lv_obj_has_state(entry,LV_STATE_DISABLED));
    tab5_ui_status(CP_DETACHED,CP_ERR_NONE);click(entry);
    tab5_ui_status(CP_STREAMING,CP_ERR_NONE);
    assert(lv_obj_has_flag(overlay,LV_OBJ_FLAG_HIDDEN) && lv_obj_has_flag(entry,LV_OBJ_FLAG_HIDDEN));
    const carplay_video_profile_t *profile=carplay_video_profile_current();
    static uint8_t yuv[890*240*3/2];
    assert(tab5_ui_frame(yuv,profile->width,profile->height));
    settings_requested=true;tick(120);
    lv_obj_t *settings_heading=find_text(screen,BSP_SETTINGS_TITLE);assert(settings_heading);
    lv_obj_t *settings=lv_obj_get_parent(settings_heading);
    lv_obj_t *volume=find_text(settings,"Volume"),*brightness=find_text(settings,"Brightness");
    lv_obj_t *back=button(settings,LV_SYMBOL_LEFT "  Back to CarPlay");
    lv_obj_update_layout(settings);
    lv_area_t va,ba,back_area;lv_obj_get_coords(volume,&va);lv_obj_get_coords(brightness,&ba);lv_obj_get_coords(back,&back_area);
    assert(va.y2<ba.y1 && ba.y2+88<back_area.y1 && back_area.y2<SCREEN_H);
    save("artifacts/ui-settings.ppm");
#if CONFIG_BOARD_M5STACK_COREP4X
    click(button(settings,"Body"));
    click(button(settings,"Red"));assert(body_status.mode==SC_RGB);
    click(button(settings,"Green"));assert(body_status.mode==SC_RGB);
    click(button(settings,"Blue"));assert(body_status.mode==SC_RGB);
    click(button(settings,"Dance"));assert(body_status.mode==SC_DANCE);
    click(button(settings,"STOP"));assert(body_status.mode==SC_STOP);
    body_status.calibration_released=true;tick(120);
    assert(lv_obj_has_state(button(settings,"Dance"),LV_STATE_DISABLED));
    assert(lv_obj_has_state(button(settings,"Center"),LV_STATE_DISABLED));
    body_status.calibration_released=false;tick(120);
    body_status.motion_usb_blocked=true;tick(120);
    assert(!lv_obj_has_state(button(settings,"Idle"),LV_STATE_DISABLED));
    assert(!lv_obj_has_state(button(settings,"Dance"),LV_STATE_DISABLED));
    assert(!lv_obj_has_state(button(settings,"Alert"),LV_STATE_DISABLED));
    click(button(settings,"Dance"));assert(body_status.mode==SC_DANCE);
    assert(!find_text(settings,"Unplug iPhone cable for motion"));
    save("artifacts/ui-body-demos-usb.ppm");
    body_status.motion_usb_blocked=false;tick(120);
    click(button(settings,"Idle"));assert(body_status.mode==SC_IDLE);
    click(button(settings,"Alert"));assert(body_status.mode==SC_ALERT);
    click(button(settings,"STOP"));assert(body_status.mode==SC_STOP);
    click(button(settings,"Center"));assert(body_status.mode==SC_MANUAL && body_status.yaw==0 && body_status.pitch==5);
    assert(find_text(settings,"Head pitch: 5"));
    click(button(settings,"STOP"));assert(body_status.mode==SC_STOP);
    save("artifacts/ui-body-demos.ppm");
    body_status.servos=false;tick(120);
    assert(lv_obj_has_state(button(settings,"Dance"),LV_STATE_DISABLED));
    click(button(settings,"Night"));assert(body_status.mode==SC_NIGHT);
    click(button(settings,"STOP"));assert(body_status.mode==SC_STOP);
    save("artifacts/ui-body.ppm");
    body_status.motor_test_enabled=true;body_status.motor_test_only=true;
    click(button(settings,"Motor test"));
    lv_obj_t *motor_panel=lv_obj_get_parent(find_text(screen,"Motor test (USB-C allowed)"));assert(motor_panel);
    assert(lv_obj_has_state(button(motor_panel,"Yaw -2 deg"),LV_STATE_DISABLED));
    click(button(motor_panel,"Detect motors"));assert(motor_detects==1 && !motor_jogs);
    body_status.test_state=SC_TEST_USB;tick(120);
    assert(find_text(motor_panel,"Detect motors again\nID1 raw 0 | OK (0)\nID2 raw 0 | OK (0)"));
    assert(lv_obj_has_state(button(motor_panel,"Pitch +2 deg"),LV_STATE_DISABLED));
    body_status.test_state=SC_TEST_FAULT;body_status.test_raw[0]=body_status.test_raw[1]=-1;
    body_status.test_error[0]=body_status.test_error[1]=ESP_ERR_TIMEOUT;
    test_diagnostic.version=1;test_diagnostic.battery_mv[1]=3990;tick(120);
    assert(find_text(motor_panel,"Body 3990mV | RX 0 / 0 bytes"));
    assert(lv_obj_has_state(button(motor_panel,"Yaw -2 deg"),LV_STATE_DISABLED));
    tick(200);save("artifacts/ui-motor-fault.ppm");
    test_diagnostic.search_count=1;test_diagnostic.found[0].id=4;test_diagnostic.found[0].baud=500000;tick(120);
    assert(find_text(motor_panel,"Found ID4 @ 500000 baud; details saved"));
    test_diagnostic.off_error=ESP_FAIL;tick(120);
    assert(find_text(motor_panel,"VM off unconfirmed. Power down."));
    test_diagnostic.off_error=ESP_OK;test_diagnostic.search_count=0;
    body_status.test_error[0]=body_status.test_error[1]=ESP_OK;
    body_status.test_state=SC_TEST_READY;body_status.test_raw[0]=460;body_status.test_raw[1]=716;tick(120);
    assert(!lv_obj_has_state(button(motor_panel,"Yaw -2 deg"),LV_STATE_DISABLED));tick(200);
    save("artifacts/ui-motor-test.ppm");
    click(button(motor_panel,"Yaw -2 deg"));assert(motor_jogs==1 && jog_axis==0 && jog_direction==-1);
    assert(lv_obj_has_state(button(motor_panel,"Yaw +2 deg"),LV_STATE_DISABLED));
    body_status.test_state=SC_TEST_READY;tick(120);
    click(button(motor_panel,"Pitch +2 deg"));assert(motor_jogs==2 && jog_axis==1 && jog_direction==1);
    click(button(motor_panel,"STOP"));assert(body_status.test_state==SC_TEST_OFF);
    assert(lv_obj_has_state(button(motor_panel,"Yaw -2 deg"),LV_STATE_DISABLED));
    click(button(motor_panel,"Back"));assert(lv_obj_has_flag(motor_panel,LV_OBJ_FLAG_HIDDEN));
    click(button(settings,"Wi-Fi"));save("artifacts/ui-network.ppm");
    click(button(settings,"Video"));save("artifacts/ui-video.ppm");
    lv_obj_t *video_page=lv_obj_get_parent(find_text(settings,"Resolution (active: 320x320)"));
    lv_obj_t *dropdowns[2];unsigned found=0;
    for(unsigned i=0;i<lv_obj_get_child_count(video_page);++i) {
        lv_obj_t *child=lv_obj_get_child(video_page,i);
        if(lv_obj_check_type(child,&lv_dropdown_class)) { assert(found<2);dropdowns[found++]=child; }
    }
    assert(found==2);lv_dropdown_set_selected(dropdowns[0],1);lv_dropdown_set_selected(dropdowns[1],2);
    display_save_error=ESP_FAIL;click(button(video_page,"Save & restart"));tick(600);
    assert(!display_saves && !restarts && find_text(video_page,"Couldn't save. Please try again."));display_save_error=ESP_OK;
    click(button(video_page,"Save"));assert(saved_profile==1 && saved_scale==2 && display_saves==1 && !restarts);
    assert(find_text(video_page,"Saved. Applies after receiver restart."));
    lv_obj_update_layout(video_page);
    lv_area_t saved_area,save_area;lv_obj_get_coords(find_text(video_page,"Saved. Applies after receiver restart."),&saved_area);
    lv_obj_get_coords(button(video_page,"Save"),&save_area);assert(saved_area.y2<save_area.y1 && save_area.y2<back_area.y1);
    save("artifacts/ui-video-save.ppm");
    click(button(video_page,"Save & restart"));assert(display_saves==2 && !restarts);tick(500);assert(restarts==1);
    click(button(settings,"Device"));
#endif
    click(back);
    puts("Production LVGL UI: cancel, unplug/drain gate, repeat, progress, errors and streaming visibility passed");
}
