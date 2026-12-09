// SPDX-License-Identifier: GPL-3.0-or-later
#include "stackchan_motion.h"
#include <math.h>
#include <string.h>

bool sc_test_jog_target(int current, int anchor, int direction, int low, int high, int *target)
{
    if (!target || (direction != -1 && direction != 1) || low < 0 || high > 1000 || low >= high ||
        anchor < low || anchor > high || current < low || current > high ||
        current < anchor - 16 || current > anchor + 16) return false;
    const int next = current + direction * 6;
    if (next < low || next > high || next < anchor - 16 || next > anchor + 16) return false;
    *target = next;
    return true;
}
static int clamp(int value, int low, int high) { return value < low ? low : value > high ? high : value; }
static int approach(int value, int target, int step) { return value < target ? (value + step < target ? value + step : target) : (value - step > target ? value - step : target); }
bool sc_limits_valid(const sc_limits *v) { return v && v->yaw_limit >= 10 && v->yaw_limit <= 128 && v->pitch_min >= 5 && v->pitch_max <= 85 && v->pitch_min < v->pitch_max && v->brightness <= 100; }
int sc_neutral_pitch(const sc_limits *v) { return clamp(0,v->pitch_min,v->pitch_max); }
bool sc_pitch_center_zero(const sc_limits *v,int center,int direction,int low,int high,int *zero)
{
    if(!sc_limits_valid(v) || !zero || (direction!=1 && direction!=-1) || low<0 || high>1000 || low>=high || center<low || center>high) return false;
    const int candidate=center-direction*sc_neutral_pitch(v)*16/5;
    const int a=candidate+direction*v->pitch_min*16/5,b=candidate+direction*v->pitch_max*16/5;
    if(candidate<0 || candidate>1000 || a<low || a>high || b<low || b>high) return false;
    *zero=candidate;return true;
}
void sc_motion_init(sc_motion *m, const sc_limits *v, int yaw, int pitch)
{
    memset(m, 0, sizeof(*m)); m->limits = *v;
    /* Seed from measured feedback. A head resting just outside the requested
     * range must slew into it, rather than jumping to a clamped first pose. */
    m->yaw = yaw; m->pitch = pitch;
    m->target_yaw = clamp(yaw, -v->yaw_limit * 10, v->yaw_limit * 10);
    m->target_pitch = clamp(pitch, v->pitch_min * 10, v->pitch_max * 10);
}
bool sc_motion_mode(sc_motion *m, sc_mode mode)
{
    if (!m || mode < SC_STOP || mode >= SC_MODE_COUNT) return false;
    m->mode = mode; m->elapsed = 0; m->next_look = 0;
    m->anchor_yaw = clamp(m->yaw,-m->limits.yaw_limit*10,m->limits.yaw_limit*10);
    m->anchor_pitch = clamp(m->pitch,m->limits.pitch_min*10,m->limits.pitch_max*10);
    m->target_yaw = m->anchor_yaw; m->target_pitch = m->anchor_pitch;
    m->motors = mode == SC_IDLE || mode == SC_DANCE || mode == SC_ALERT || mode == SC_MANUAL;
    memset(m->rgb, 0, sizeof(m->rgb));
    return true;
}
bool sc_motion_manual(sc_motion *m, int yaw, int pitch)
{
    if (yaw < -m->limits.yaw_limit || yaw > m->limits.yaw_limit || pitch < m->limits.pitch_min || pitch > m->limits.pitch_max) return false;
    sc_motion_mode(m, SC_MANUAL); m->target_yaw = yaw * 10; m->target_pitch = pitch * 10; return true;
}
void sc_motion_rgb(sc_motion *m, uint8_t red, uint8_t green, uint8_t blue)
{
    sc_motion_mode(m, SC_RGB);
    m->solid_rgb[0]=red; m->solid_rgb[1]=green; m->solid_rgb[2]=blue;
}
void sc_motion_tick(sc_motion *m, unsigned dt, uint32_t random)
{
    if (dt > 100) dt = 100; /* Stall recovery must not jump across the room. */
    m->elapsed += dt;
    const int limit = m->limits.yaw_limit * 10;
    const int low = m->limits.pitch_min * 10, high = m->limits.pitch_max * 10;
    uint8_t r = 0, g = 0, b = 0;
    unsigned night_red_steps=0;
    if (m->mode == SC_RGB) {
        r=m->solid_rgb[0]; g=m->solid_rgb[1]; b=m->solid_rgb[2];
    } else if (m->mode == SC_IDLE && m->elapsed >= m->next_look) {
        /* Look around the pose measured on entry, not a fixed 45-degree tilt. */
        const int left=clamp(m->anchor_yaw-300,-limit,limit),right=clamp(m->anchor_yaw+300,-limit,limit);
        const int down=clamp(m->anchor_pitch-40,low,high),up=clamp(m->anchor_pitch+40,low,high);
        m->target_yaw = left+(int)(random%(unsigned)(right-left+1));
        m->target_pitch = down+(int)((random>>12)%(unsigned)(up-down+1));
        m->next_look = m->elapsed + 2000 + (random >> 20) % 3000;
    } else if (m->mode == SC_DANCE) {
        const float phase = (m->elapsed % 3200) * (6.2831853f / 3200);
        m->target_yaw = clamp(m->anchor_yaw+(int)(sinf(phase)*250),-limit,limit);
        m->target_pitch = clamp(m->anchor_pitch+(int)(sinf(phase*2)*60),low,high);
        static const uint8_t colors[][3] = {{255,30,70},{30,180,255},{180,40,255},{255,160,20}};
        const uint8_t *c = colors[(m->elapsed / 160) % 4];
        if (m->elapsed % 160 < 110) { r = c[0]; g = c[1]; b = c[2]; }
    } else if (m->mode == SC_NIGHT) {
        const float wave=(1-cosf((m->elapsed%4000)*(6.2831853f/4000)))/2;
        const unsigned peak=(255*m->limits.brightness/100)>>3;
        /* IOE accepts RGB565. Independent RGB888 truncation at low levels can
         * leave green alone. Quantize red first and derive the warm hue from
         * that value. Interleave fractional steps across all twelve LEDs,
         * balancing the sides within one quantization step. Keep a small
         * floor so dark transitions do not jump by a large relative amount. */
        const unsigned floor=peak>1?2:peak;
        if(peak) night_red_steps=floor*12+(unsigned)((peak-floor)*12*wave+0.5f);
    } else if (m->mode == SC_ALERT) {
        /* Patrol traverses both configured endpoints without wrapping the yaw motor. */
        const unsigned half = (unsigned)(2 * limit * 1000 / 400); /* 40 degrees/s */
        /* Begin the patrol at the entry yaw, without a preliminary centering
         * or trip to an endpoint. Pitch stays at the entry pose throughout. */
        const unsigned offset=(unsigned)((m->anchor_yaw+limit)*1000/400);
        const unsigned t = (m->elapsed%(half*2)+offset)%(half*2);
        m->target_yaw = t < half ? -limit + (int)(2 * limit * t / half) : limit - (int)(2 * limit * (t - half) / half);
        m->target_pitch = m->anchor_pitch;
    }
    if (m->motors) {
        const int step = (int)dt * 600 / 1000;
        m->yaw = approach(m->yaw, clamp(m->target_yaw, -limit, limit), step);
        m->pitch = approach(m->pitch, clamp(m->target_pitch, low, high), step);
    }
    for (unsigned i = 0; i < 12; ++i) {
        if(m->mode==SC_NIGHT) {
            static const unsigned rank[]={0,4,8,2,6,10,1,5,9,3,7,11};
            const unsigned red=night_red_steps/12+(rank[i]<night_red_steps%12);
            const unsigned green=(red*150*63+(31*255)/2)/(31*255);
            const unsigned blue=(red*45+127)/255;
            m->rgb[i][0]=red<<3;m->rgb[i][1]=green<<2;m->rgb[i][2]=blue<<3;
            continue;
        }
        if (m->mode == SC_ALERT) {
            /* Separate six-LED sides: blue on the first, red on the second.
             * Alternate illumination; never swap each side's assigned color. */
            const bool blue_side=i<6, lit=((m->elapsed/250)%2)==(blue_side?0:1);
            r=lit&&!blue_side?255:0;g=0;b=lit&&blue_side?255:0;
        }
        m->rgb[i][0] = r * m->limits.brightness / 100;
        m->rgb[i][1] = g * m->limits.brightness / 100;
        m->rgb[i][2] = b * m->limits.brightness / 100;
    }
}
const char *sc_mode_name(sc_mode mode)
{
    static const char *names[] = {"stop", "idle", "dance", "night", "alert", "manual", "rgb"};
    return mode >= SC_STOP && mode < SC_MODE_COUNT ? names[mode] : "unknown";
}
bool sc_mode_parse(const char *s, sc_mode *mode)
{
    if (!s || !mode) return false;
    for (sc_mode i = SC_STOP; i < SC_MANUAL; ++i) if (!strcmp(s, sc_mode_name(i))) { *mode = i; return true; }
    return false;
}
sc_mode sc_mode_cycle(sc_mode mode, int direction) { return (sc_mode)(((mode < SC_MANUAL ? (int)mode : 0) + (direction > 0 ? 1 : 4)) % 5); }
int sc_gesture_update(sc_gesture *g, unsigned zones, uint32_t now)
{
    zones &= 7;
    if (!zones) {
        if (!g->released_at) g->released_at = now;
        if (now - g->released_at >= 100) { g->seen = 0; g->latched = false; g->held = false; }
        return 0;
    }
    g->released_at = 0; g->last_touch = now;
    if (g->seen && !g->latched && now - g->first[0] > 1500 && now - g->first[1] > 1500 && now - g->first[2] > 1500) g->seen = 0;
    for (unsigned i = 0; i < 3; ++i) if ((zones & (1u << i)) && !(g->seen & (1u << i))) { g->seen |= 1u << i; g->first[i] = now; }
    if (zones == 2 && !g->held && now - g->first[1] >= 1200) { g->held = g->latched = true; return 2; }
    if (g->latched || g->seen != 7) return 0;
    const int32_t a = (int32_t)(g->first[1] - g->first[0]), b = (int32_t)(g->first[2] - g->first[1]);
    if (a >= 30 && a <= 600 && b >= 30 && b <= 600) { g->latched = true; return 1; }
    if (a <= -30 && a >= -600 && b <= -30 && b >= -600) { g->latched = true; return -1; }
    return 0;
}
size_t sc_servo_packet(uint8_t *out, size_t cap, uint8_t id, uint8_t cmd, const uint8_t *params, size_t n)
{
    if (!out || n > 249 || cap < n + 6 || (n && !params)) return 0;
    out[0] = out[1] = 0xff; out[2] = id; out[3] = (uint8_t)n + 2; out[4] = cmd;
    unsigned sum = id + out[3] + cmd;
    for (size_t i = 0; i < n; ++i) { out[5 + i] = params[i]; sum += params[i]; }
    out[n + 5] = (uint8_t)~sum;
    return n + 6;
}
bool sc_servo_status(const uint8_t *p, size_t n, uint8_t id, size_t payload)
{
    if (!p || n != payload + 6 || p[0] != 255 || p[1] != 255 || p[2] != id || p[3] != payload + 2 || p[4]) return false;
    unsigned sum = 0; for (size_t i = 2; i < n; ++i) sum += p[i]; return (sum & 255) == 255;
}
bool sc_servo_reply(const uint8_t *stream, size_t length, uint8_t id, uint8_t reg,
                    size_t payload, uint8_t *out, uint8_t *fault)
{
    if (!stream || !out || !fault || payload > 10) return false;
    const size_t frame = payload + 6;
    for (size_t i = 0; i + frame <= length; ++i) {
        const uint8_t *p = stream + i;
        if (p[0] != 255 || p[1] != 255 || p[2] != id || p[3] != payload + 2 || (p[4] & 0x80)) continue;
        unsigned sum = 0;
        for (size_t k = 2; k < frame; ++k) sum += p[k];
        if ((sum & 255) != 255) continue;
        if (payload == 2 && p[4] == 2 && p[5] == reg && p[6] == payload) continue; /* READ echo. */
        memcpy(out, p + 5, payload); *fault = p[4]; return true;
    }
    return false;
}
int sc_yaw_raw(int angle, int zero) { return clamp(zero + angle * 16 / 50, 0, 1000); }
int sc_pitch_raw(int angle, int zero) { return clamp(zero + angle * 16 / 50, 0, 1000); }
