/* Boot-by-boot trial rules for a new CarPlay video profile. */
#include <assert.h>
#include <string.h>
#include "../components/airplay_control/carplay_video_profile.c"
#if CONFIG_BOARD_M5STACK_COREP4X
#define SAFE_HEIGHT 320
#define FIRST_TRIAL 400
#define SECOND_TRIAL 480
#define EXPECTED_NAMESPACE "corep4x_video"
#else
#define SAFE_HEIGHT 192
#define FIRST_TRIAL 288
#define SECOND_TRIAL 384
#define EXPECTED_NAMESPACE "tab5_video"
#endif
unsigned test_requested_height;
static struct { uint16_t profile_h,wanted; uint8_t probe,fallback,scale,budget; bool h,w,p,f,s,b; } flash,ram;
static esp_err_t commit_error;
esp_err_t nvs_open(const char *space,int mode,nvs_handle_t *handle) {
    (void)mode; assert(!strcmp(space,EXPECTED_NAMESPACE)); *handle=1; ram=flash; return ESP_OK;
}
esp_err_t nvs_get_u8(nvs_handle_t h,const char *k,uint8_t *v) {
    (void)h; if(!strcmp(k,"probe") && ram.p) *v=ram.probe; else if(!strcmp(k,"fallback") && ram.f) *v=ram.fallback;
    else if(!strcmp(k,"ui_scale") && ram.s) *v=ram.scale;
    else if(!strcmp(k,"budget_rev") && ram.b) *v=ram.budget; else return 1;
    return ESP_OK;
}
esp_err_t nvs_get_u16(nvs_handle_t h,const char *k,uint16_t *v) {
    (void)h; if(!strcmp(k,"profile_h") && ram.h) *v=ram.profile_h; else if(!strcmp(k,"wanted") && ram.w) *v=ram.wanted; else return 1;
    return ESP_OK;
}
esp_err_t nvs_set_u8(nvs_handle_t h,const char *k,uint8_t v) {
    (void)h; if(!strcmp(k,"probe")) { ram.probe=v; ram.p=true; }
    else if(!strcmp(k,"ui_scale")) { ram.scale=v;ram.s=true; }
    else if(!strcmp(k,"budget_rev")) { ram.budget=v;ram.b=true; }
    else { assert(!strcmp(k,"fallback")); ram.fallback=v; ram.f=true; }
    return ESP_OK;
}
esp_err_t nvs_set_u16(nvs_handle_t h,const char *k,uint16_t v) {
    (void)h; if(!strcmp(k,"profile_h")) { ram.profile_h=v; ram.h=true; } else { assert(!strcmp(k,"wanted")); ram.wanted=v; ram.w=true; }
    return ESP_OK;
}
esp_err_t nvs_commit(nvs_handle_t h) { (void)h; if(commit_error) return commit_error;flash=ram; return ESP_OK; }
void nvs_close(nvs_handle_t h) { (void)h; }
static unsigned boot(unsigned requested) {
    test_requested_height=requested; initialized=false; active=0; fell_back=false;
#if CONFIG_BOARD_M5STACK_COREP4X
    display_scale_loaded=false;display_scale=0;
#endif
    return carplay_video_profile_current()->height;
}
int main(void) {
    /* A board already running the old firmware: SAFE_HEIGHT stored, no "wanted" key. */
    flash.profile_h=SAFE_HEIGHT; flash.h=true; flash.probe=0; flash.p=true;
    assert(boot(SAFE_HEIGHT)==SAFE_HEIGHT && !carplay_video_profile_did_fallback());
    /* Boots without a phone never count against the trial. */
    assert(boot(FIRST_TRIAL)==FIRST_TRIAL); assert(boot(FIRST_TRIAL)==FIRST_TRIAL); assert(boot(FIRST_TRIAL)==FIRST_TRIAL);
    /* A crash, or an end before the verdict, returns to the safe profile. */
    assert(carplay_video_profile_begin());
    assert(boot(FIRST_TRIAL)==SAFE_HEIGHT && carplay_video_profile_did_fallback());
    /* Same request again: no second trial. */
    assert(boot(FIRST_TRIAL)==SAFE_HEIGHT && carplay_video_profile_did_fallback());
    /* A new request is a new trial, and confirming it makes it permanent. */
    assert(boot(SECOND_TRIAL)==SECOND_TRIAL && !carplay_video_profile_did_fallback());
    assert(carplay_video_profile_begin()); carplay_video_profile_confirm();
    /* A settled profile is not a trial, so it is never judged again. */
    assert(boot(SECOND_TRIAL)==SECOND_TRIAL && !carplay_video_profile_begin() && boot(SECOND_TRIAL)==SECOND_TRIAL);
    /* Too slow: the running session keeps its profile, the next boot does not. */
    assert(boot(FIRST_TRIAL)==FIRST_TRIAL);
    carplay_video_profile_begin(); carplay_video_profile_fallback();
    assert(boot(FIRST_TRIAL)==SAFE_HEIGHT && carplay_video_profile_did_fallback());
    /* An unknown height falls back instead of advertising nothing. */
    assert(boot(999)==SAFE_HEIGHT && carplay_video_profile_did_fallback());
    /* Touch keeps the layout height when the video is squeezed. */
#if CONFIG_BOARD_M5STACK_COREP4X
    assert(boot(SAFE_HEIGHT)==SAFE_HEIGHT && carplay_video_profile_touch_height()==320);
    assert(boot(FIRST_TRIAL)==FIRST_TRIAL && carplay_video_profile_touch_height()==400);
#else
    assert(boot(SAFE_HEIGHT)==SAFE_HEIGHT && carplay_video_profile_touch_height()==364);
    assert(boot(FIRST_TRIAL)==FIRST_TRIAL && carplay_video_profile_touch_height()==170);
#endif
    /* A confirmed safe profile is not experimental. */
    assert(boot(SAFE_HEIGHT)==SAFE_HEIGHT && !carplay_video_profile_did_fallback());
#if CONFIG_BOARD_M5STACK_COREP4X
    assert(corep4x_display_scale_index()==0);
    assert(corep4x_display_save(1,2)==ESP_OK);
    assert(corep4x_display_pending_profile_index()==1 && corep4x_display_pending_scale_index()==2);
    /* Saving cannot change the active /info or HID during a phone session. */
    assert(carplay_video_profile_current()->height==320 && corep4x_display_scale_index()==0);
    assert(boot(SAFE_HEIGHT)==400 && corep4x_display_scale_index()==2);
    assert(corep4x_display_save(3,0)==ESP_ERR_INVALID_ARG);
    assert(corep4x_display_save(0,3)==ESP_ERR_INVALID_ARG);
    commit_error=7;assert(corep4x_display_save(0,0)==7);commit_error=0;
    assert(corep4x_display_pending_profile_index()==1 && corep4x_display_pending_scale_index()==2);
    flash.scale=255;assert(boot(SAFE_HEIGHT)==400 && corep4x_display_scale_index()==0);
    assert(corep4x_display_save(0,0)==ESP_OK);
    assert(boot(SAFE_HEIGHT)==320 && corep4x_display_scale_index()==0);
    /* An already accepted old 6fps profile must be judged again at 16fps. */
    flash.profile_h=480;flash.budget=0;flash.probe=0;
    assert(boot(SAFE_HEIGHT)==480 && carplay_video_profile_current()->fps==16);
    assert(carplay_video_profile_begin());
    assert(boot(SAFE_HEIGHT)==320 && carplay_video_profile_did_fallback());
#endif
    return 0;
}
