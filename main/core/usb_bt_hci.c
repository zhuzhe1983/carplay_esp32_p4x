// SPDX-License-Identifier: GPL-3.0-or-later
#include "usb_bt_hci.h"
#include "usb_descriptors.h"
#include <string.h>

static uint16_t le16(const uint8_t *p) { return p[0] | ((uint16_t)p[1] << 8); }
static bool complete(const cp_bt_descriptor *d, unsigned endpoints, bool bad)
{
    return !bad && endpoints == 3 && d->event_in && d->acl_in && d->acl_out;
}
bool cp_bt_discover(const uint8_t *config, size_t length, cp_bt_descriptor *out)
{
    if (!out || !usb_descriptors_walk(config,length,NULL,NULL)) return false;
    cp_bt_descriptor candidate = {0}, found = {0};
    unsigned endpoints = 0, matches = 0;
    bool active = false, bad = false;
    const size_t total = le16(config+2);
    for (size_t off = config[0]; off < total; off += config[off]) {
        const uint8_t *d = config+off;
        if (d[1] == 4) {
            if (active && complete(&candidate,endpoints,bad)) { found=candidate; ++matches; }
            active=d[3]==0 && d[4]==3 && d[5]==0xe0 && d[6]==1 && d[7]==1;
            memset(&candidate,0,sizeof(candidate));
            candidate.interface=d[2]; endpoints=0; bad=false;
        } else if (active && d[1] == 5) {
            ++endpoints;
            const uint8_t ep=d[2], kind=d[3]&3;
            const uint16_t mps=le16(d+4);
            if (!(ep&15) || (ep&0x70) || !mps || mps>1024) { bad=true; continue; }
            if (kind==3 && (ep&0x80) && !candidate.event_in) {
                candidate.event_in=ep; candidate.event_mps=mps;
                if (!d[6]) bad=true;
            } else if (kind==2 && (ep&0x80) && !candidate.acl_in) {
                candidate.acl_in=ep; candidate.acl_in_mps=mps;
            } else if (kind==2 && !(ep&0x80) && !candidate.acl_out) {
                candidate.acl_out=ep; candidate.acl_out_mps=mps;
            } else bad=true;
        }
    }
    if (active && complete(&candidate,endpoints,bad)) { found=candidate; ++matches; }
    /* Do not guess which controller to reset in a multi-controller function. */
    if (matches!=1 || found.event_in==found.acl_in) return false;
    *out=found;
    return true;
}

static const uint16_t commands[]={0x0c03,0x1001,0x1003,0x1005,0x1009};
static const uint8_t reply_lengths[]={6,14,14,13,12};
void cp_bt_preflight_init(cp_bt_preflight *p)
{
    memset(p,0,sizeof(*p)); p->credits=1;
}
bool cp_bt_preflight_command(cp_bt_preflight *p, uint8_t command[3])
{
    if (!p || !command || p->failed || p->ready || p->waiting || !p->credits ||
        p->step>=sizeof(commands)/sizeof(*commands)) return false;
    p->opcode=commands[p->step];
    command[0]=p->opcode; command[1]=p->opcode>>8; command[2]=0;
    p->waiting=true; --p->credits;
    return true;
}
bool cp_bt_preflight_event(cp_bt_preflight *p, const uint8_t *e, size_t n)
{
    if (!p || !e || n<2 || n!=(size_t)e[1]+2) return false;
    if (p->failed || p->ready) return true;
    if (e[0]==0x0f) { /* Command Status: success is not Command Complete. */
        if (n!=6) return false;
        p->credits=e[3];
        if (p->waiting && le16(e+4)==p->opcode && e[2]) {
            p->hci_error=e[2]; p->failed=true; p->waiting=false;
        }
        return true;
    }
    if (e[0]!=0x0e) return true;
    if (n<5) return false;
    p->credits=e[2];
    if (!p->waiting || le16(e+3)!=p->opcode) return true;
    if (n<6) return false;
    if (e[5]) { p->hci_error=e[5]; p->failed=true; p->waiting=false; return true; }
    if (p->step>=sizeof(reply_lengths) || n!=reply_lengths[p->step]) return false;
    cp_bt_controller *c=&p->controller;
    switch (p->step) {
    case 1:
        c->hci_version=e[6]; c->hci_revision=le16(e+7); c->lmp_version=e[9];
        c->manufacturer=le16(e+10); c->lmp_subversion=le16(e+12);
        break;
    case 2:
        memcpy(c->features,e+6,8);
        c->classic=!(c->features[4]&0x20); c->ssp=(c->features[6]&8)!=0;
        break;
    case 3:
        c->acl_size=le16(e+6); c->acl_count=le16(e+9);
        if (!c->acl_size || !c->acl_count) { p->failed=true; return false; }
        break;
    case 4: {
        bool zero=true, broadcast=true;
        for (unsigned i=0;i<6;++i) {
            c->address[i]=e[11-i]; zero &= c->address[i]==0; broadcast &= c->address[i]==255;
        }
        if (zero || broadcast) { p->failed=true; return false; }
        break;
    }
    default: break;
    }
    p->waiting=false;
    p->ready=++p->step==sizeof(commands)/sizeof(*commands);
    return true;
}
