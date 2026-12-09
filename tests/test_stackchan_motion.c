// SPDX-License-Identifier: GPL-3.0-or-later
#include "stackchan_motion.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static void gesture_tests(void)
{
    sc_gesture g = {0};
    assert(!sc_gesture_update(&g,1,100)); assert(!sc_gesture_update(&g,3,180));
    assert(sc_gesture_update(&g,6,260)==1); assert(!sc_gesture_update(&g,7,400));
    sc_gesture_update(&g,0,420);sc_gesture_update(&g,0,540);
    assert(!sc_gesture_update(&g,4,600));assert(!sc_gesture_update(&g,6,680));
    assert(sc_gesture_update(&g,3,760)==-1);
    memset(&g,0,sizeof(g));assert(!sc_gesture_update(&g,7,100));assert(!sc_gesture_update(&g,7,250));
    memset(&g,0,sizeof(g));assert(!sc_gesture_update(&g,1,100));assert(!sc_gesture_update(&g,2,800));assert(!sc_gesture_update(&g,4,1500));
    memset(&g,0,sizeof(g));assert(!sc_gesture_update(&g,2,100));assert(!sc_gesture_update(&g,2,1299));assert(sc_gesture_update(&g,2,1300)==2);assert(!sc_gesture_update(&g,2,1500));
}
int main(void)
{
    int goal = -1;
    assert(sc_test_jog_target(460,460,1,0,1000,&goal) && goal == 466);
    assert(sc_test_jog_target(460,460,-1,0,1000,&goal) && goal == 454);
    assert(sc_test_jog_target(466,460,1,0,1000,&goal) && goal == 472);
    assert(!sc_test_jog_target(472,460,1,0,1000,&goal)); /* Five-degree window. */
    assert(!sc_test_jog_target(-1,460,1,0,1000,&goal));
    assert(!sc_test_jog_target(1001,460,-1,0,1000,&goal));
    assert(!sc_test_jog_target(460,460,1,0,0,&goal)); /* PWM/wheel mode. */
    assert(!sc_test_jog_target(460,460,1,0,465,&goal)); /* EEPROM travel limit. */
    assert(!sc_test_jog_target(460,460,0,0,1000,&goal));
    assert(!sc_test_jog_target(460,460,1,0,1000,NULL));
    assert(!sc_test_jog_target(480,460,-1,0,1000,&goal)); /* Unexpected drift. */
    assert(sc_test_jog_target(200,200,1,0,1000,&goal) && goal == 206); /* No clamp to a preset pose. */
    sc_limits limits={.yaw_limit=128,.pitch_min=5,.pitch_max=85,.brightness=30};
    assert(sc_limits_valid(&limits));limits.yaw_limit=129;assert(!sc_limits_valid(&limits));limits.yaw_limit=128;
    /* A measured pose can rest outside the configured targets. Enter the
     * range at the speed limit, without a clamped first-frame jump. */
    sc_motion entering;sc_motion_init(&entering,&limits,1400,6);
    assert(entering.yaw==1400 && entering.pitch==6);
    assert(sc_motion_manual(&entering,0,30));
    for(unsigned i=0;i<150;++i) {
        const int y=entering.yaw,p=entering.pitch;
        sc_motion_tick(&entering,20,0);
        assert(abs(entering.yaw-y)<=12 && abs(entering.pitch-p)<=12);
        if(!i) assert(entering.yaw>1280 && entering.pitch<50);
    }
    assert(entering.yaw==0 && entering.pitch==300);
    assert(sc_neutral_pitch(&limits)==5);
    int calibrated=-1;
    assert(sc_pitch_center_zero(&limits,636,1,20,1000,&calibrated) && calibrated==620);
    assert(sc_pitch_center_zero(&limits,332,1,20,1000,&calibrated) && calibrated==316);
    assert(sc_pitch_raw(sc_neutral_pitch(&limits)*10,calibrated)==332);
    assert(!sc_pitch_center_zero(&limits,10,1,20,1000,&calibrated));
    assert(!sc_pitch_center_zero(&limits,900,1,20,1000,&calibrated));
    assert(sc_pitch_center_zero(&limits,900,-1,20,1000,&calibrated) && calibrated==916);
    assert(sc_pitch_raw(-sc_neutral_pitch(&limits)*10,calibrated)==900);
    const int entry_poses[][2]={{370,100},{-900,400},{1250,830},{0,6}};
    const sc_mode relative_modes[]={SC_IDLE,SC_DANCE,SC_ALERT};
    for(unsigned p=0;p<sizeof(entry_poses)/sizeof(entry_poses[0]);++p) {
        for(unsigned k=0;k<sizeof(relative_modes)/sizeof(relative_modes[0]);++k) {
            sc_motion r;sc_motion_init(&r,&limits,entry_poses[p][0],entry_poses[p][1]);
            assert(sc_motion_mode(&r,relative_modes[k]));
            const int ay=r.anchor_yaw,ap=r.anchor_pitch;
            for(unsigned t=0;t<1600;++t) {
                const int y=r.yaw,pt=r.pitch;
                sc_motion_tick(&r,20,0x572190abu+t*174791u);
                assert(abs(r.yaw-y)<=12 && abs(r.pitch-pt)<=12);
                assert(r.target_yaw>=-1280 && r.target_yaw<=1280 && r.target_pitch>=50 && r.target_pitch<=850);
                if(relative_modes[k]==SC_IDLE) assert(abs(r.target_yaw-ay)<=300 && abs(r.target_pitch-ap)<=40);
                else if(relative_modes[k]==SC_DANCE) assert(abs(r.target_yaw-ay)<=250 && abs(r.target_pitch-ap)<=60);
                else {
                    assert(r.target_pitch==ap);
                    if(!t) assert(abs(r.target_yaw-ay)<=9); /* No initial centering / endpoint target. */
                }
            }
        }
    }
    sc_limits raised=limits;raised.pitch_min=20;assert(sc_neutral_pitch(&raised)==20);
    sc_motion m;sc_motion_init(&m,&limits,0,300);
    for(sc_mode mode=SC_IDLE;mode<SC_MANUAL;++mode) {
        assert(sc_motion_mode(&m,mode));
        int minyaw=1280,maxyaw=-1280;bool anylight=false;
        for(unsigned i=0;i<1400;++i) {
            int old=m.yaw,oldpitch=m.pitch;
            sc_motion_tick(&m,20,0x572190abu+i*174791u);
            assert(m.yaw>=-1280 && m.yaw<=1280 && m.pitch>=50 && m.pitch<=850);
            assert(m.yaw-old<=12 && old-m.yaw<=12 && m.pitch-oldpitch<=12 && oldpitch-m.pitch<=12);
            if(m.yaw<minyaw)minyaw=m.yaw;if(m.yaw>maxyaw)maxyaw=m.yaw;
            for(unsigned led=0;led<12;++led)for(unsigned c=0;c<3;++c){assert(m.rgb[led][c]<=76);if(m.rgb[led][c])anylight=true;}
        }
        if(mode==SC_NIGHT) assert(!m.motors && anylight);
        if(mode==SC_ALERT) assert(minyaw<=-1270 && maxyaw>=1270 && anylight);
        if(mode==SC_DANCE) assert(anylight);
    }
    assert(!sc_motion_manual(&m,129,30));assert(!sc_motion_manual(&m,0,4));assert(sc_motion_manual(&m,-20,25));
    assert(sc_motion_mode(&m,SC_STOP));int yaw=m.yaw,pitch=m.pitch;sc_motion_tick(&m,100,0);assert(!m.motors && m.yaw==yaw && m.pitch==pitch);
    for(unsigned i=0;i<12;++i)for(unsigned c=0;c<3;++c)assert(!m.rgb[i][c]);
    /* Solid RGB and brightness changes must never move either axis. */
    sc_motion_rgb(&m,255,0,0);sc_motion_tick(&m,20,0);
    assert(!m.motors && m.yaw==yaw && m.pitch==pitch);
    for(unsigned i=0;i<12;++i) assert(m.rgb[i][0]>0 && !m.rgb[i][1] && !m.rgb[i][2]);
    m.limits.brightness=0;sc_motion_tick(&m,20,0);
    for(unsigned i=0;i<12;++i)for(unsigned c=0;c<3;++c)assert(!m.rgb[i][c]);
    m.limits.brightness=100;sc_motion_rgb(&m,0,255,0);sc_motion_tick(&m,20,0);
    for(unsigned i=0;i<12;++i)assert(!m.rgb[i][0] && m.rgb[i][1]==255 && !m.rgb[i][2]);
    sc_motion_rgb(&m,0,0,255);sc_motion_tick(&m,20,0);
    for(unsigned i=0;i<12;++i)assert(!m.rgb[i][0] && !m.rgb[i][1] && m.rgb[i][2]==255);
    assert(sc_motion_mode(&m,SC_STOP));sc_motion_tick(&m,20,0);
    assert(!m.motors && m.yaw==yaw && m.pitch==pitch);
    for(unsigned i=0;i<12;++i)for(unsigned c=0;c<3;++c)assert(!m.rgb[i][c]);
    m.limits.brightness=30;sc_motion_mode(&m,SC_NIGHT);
    unsigned previous_light=0,levels=0;bool seen[1024]={0};
    for(unsigned t=0;t<400;++t) {
        sc_motion_tick(&m,10,0);unsigned combined=0,left=0,right=0;
        for(unsigned i=0;i<12;++i) {
            const uint8_t *c=m.rgb[i];
            const unsigned packed=((c[0]&0xf8)<<8)|((c[1]&0xfc)<<3)|(c[2]>>3);
            assert(!packed || (packed&0xf800)); /* No green-only quantization flash. */
            combined+=c[0];if(i<6)left+=c[0];else right+=c[0];
        }
        assert(left<=right+8 && right<=left+8);
        if(t) assert(combined<=previous_light+8 && previous_light<=combined+8);
        previous_light=combined;assert(combined<sizeof(seen));
        if(!seen[combined]) { seen[combined]=true;++levels; }
    }
    assert(levels>=80); /* More than the ten single-pixel levels at 30% brightness. */
    sc_motion_mode(&m,SC_ALERT);
    for(unsigned t=0;t<50;++t) {
        sc_motion_tick(&m,20,0);
        for(unsigned i=0;i<12;++i) {
            assert(!m.rgb[i][1]);
            if(i<6) assert(!m.rgb[i][0]); else assert(!m.rgb[i][2]);
        }
    }
    assert(sc_mode_cycle(SC_ALERT,1)==SC_STOP && sc_mode_cycle(SC_STOP,-1)==SC_ALERT);
    sc_mode mode;assert(sc_mode_parse("dance",&mode) && mode==SC_DANCE);assert(!sc_mode_parse("manual",&mode));assert(!sc_mode_parse("",&mode));
    assert(sc_yaw_raw(-1280,460)==51 && sc_yaw_raw(1280,460)==869);
    assert(sc_pitch_raw(50,620)==636 && sc_pitch_raw(850,620)==892);
    uint8_t p[16];const uint8_t params[]={56,2};assert(sc_servo_packet(p,sizeof(p),1,2,params,2)==8);
    const uint8_t expected[]={255,255,1,4,2,56,2,190};assert(!memcmp(p,expected,sizeof(expected)));
    const uint8_t ping[]={255,255,1,2,1,251},ping_reply[]={255,255,1,2,0,252};
    assert(sc_servo_packet(p,sizeof(p),1,1,NULL,0)==6 && !memcmp(p,ping,sizeof(ping)));
    assert(sc_servo_status(ping_reply,sizeof(ping_reply),1,0));
    assert(!sc_servo_status(ping,sizeof(ping),1,0)); /* Ping echo cannot be a discovery result. */
    assert(!sc_servo_status(ping_reply,sizeof(ping_reply),2,0));
    uint8_t payload[2],flags=255;
    uint8_t stream[]={7,255,255,1,2,0,252,255,255,1,4,2,56,2,190,255,255,1,4,0,1,204,45};
    assert(sc_servo_reply(stream,sizeof(stream),1,56,2,payload,&flags) && !flags && payload[0]==1 && payload[1]==204);
    assert(!sc_servo_reply(expected,sizeof(expected),1,56,2,payload,&flags)); /* Request echo is not feedback. */
    assert(!sc_servo_reply(stream,7,1,56,2,payload,&flags)); /* An ACK is not a position. */
    assert(!sc_servo_reply(stream,sizeof(stream),2,56,2,payload,&flags));
    uint8_t fault_reply[]={255,255,1,4,4,1,204,41};
    assert(sc_servo_reply(fault_reply,sizeof(fault_reply),1,56,2,payload,&flags) && flags==4);
    fault_reply[7]^=1;assert(!sc_servo_reply(fault_reply,sizeof(fault_reply),1,56,2,payload,&flags));
    for (unsigned fragment=0;fragment<8;++fragment) assert(!sc_servo_reply(expected,fragment,1,56,2,payload,&flags));
    uint8_t reply[]={255,255,1,4,0,1,204,45};assert(sc_servo_status(reply,sizeof(reply),1,2));reply[7]^=1;assert(!sc_servo_status(reply,sizeof(reply),1,2));
    assert(!sc_servo_status(reply,3,1,2));assert(!sc_servo_packet(p,7,1,2,params,2));
    gesture_tests();puts("StackChan: angle/speed limits, five modes, gesture order/debounce/stop and servo checksums passed");
}
