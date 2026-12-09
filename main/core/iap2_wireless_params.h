// SPDX-License-Identifier: GPL-3.0-or-later
// Wireless CSM layouts/profile ordering adapted from DiPlay/xcertplay/PlayPort:
// PlayPort 9a0882dd0ffe48e467b59d58b12d81391df55ade, protocol/src/main/java/
// com/shilapi/xcertplay/{iap2/message/Iap2Messages.kt,transport/Iap2IdentificationClient.kt}.
// Cross-checked against LIVI 6f08c8c82634d3ec661b164df91d191c984267bf,
// native/crates/iap2-csm/src/messages/{wifi,car_play,identification}.rs.
// Based on LIVI by Lasse Heitgres (https://github.com/f-io/LIVI).
// LIVI is GPL-3.0-or-later with its NOTICE attribution terms. No credentials,
// authentication implementation or Apple-issued identity data are included.
#pragma once
#include "iap2_params.h"

namespace iap2 { namespace wireless {

constexpr uint16_t identification_information = 0x1d01;
constexpr uint16_t accessory_wifi_configuration = 0x5703;
constexpr uint16_t carplay_start_session = 0x4301;
constexpr uint16_t carplay_availability = 0x4300;
constexpr uint16_t wireless_carplay_update = 0x4e0d;
constexpr uint16_t device_transport_identifier = 0x4e0e;

// Application bounds in UTF-8 bytes, excluding the wire's terminating NUL.
// These are deliberately bounded baseline inputs, not a complete MFi schema.
constexpr size_t identity_text_limit = 64;
constexpr size_t ssid_limit = 32;
constexpr size_t passphrase_limit = 63;
constexpr size_t identifier_limit = 128;
constexpr size_t ip_text_limit = 45;
constexpr size_t ip_address_limit = 4;
constexpr size_t notification_limit = 1024;
constexpr size_t parameter_limit = 32;

// Counted text does not need a trailing NUL in memory. Builders append exactly
// one NUL; parsers return borrowed views excluding that NUL. A parsed view is
// valid only while the original message buffer remains alive and unchanged.
struct Text {
    const char *data;
    size_t size;
    constexpr Text(const char *p=nullptr,size_t n=0):data(p),size(n) {}
};
template<size_t N> constexpr Text literal(const char (&value)[N]) {
    return Text(value,N-1);
}
struct BluetoothAddress { uint8_t bytes[6] = {}; };

// 0x5703 and optional 0x4301/group1/field4 have DIFFERENT namespaces.
// Value 2 is the WPA2 baseline used here (LIVI names it WPA2/WPA3 transition).
// No automatic conversion to a StartSessionSecurity value is provided.
enum class CredentialsSecurity : uint8_t { Open=0, Wpa2=2 };
enum class StartSessionSecurity : uint8_t { Wpa3Transition=3, Wpa3Only=4 };
struct SessionSecurityField {
    bool present = false; // Leave absent for the WPA2 baseline.
    StartSessionSecurity value = StartSessionSecurity::Wpa3Transition;
};
struct AccessPoint {
    Text ssid;
    Text passphrase;
    uint8_t channel = 0;
    CredentialsSecurity security = CredentialsSecurity::Wpa2;
};
struct Identification {
    Text product_name,model,manufacturer,serial,firmware,hardware;
    Text language = literal("en");
    BluetoothAddress bluetooth_address;
    // The existing project consumes 0x5201/0x5202. Enable this only while the
    // integrated control client handles those notifications and subscriptions.
    bool route_guidance = false;
};
struct Receiver {
    const Text *ip_addresses = nullptr;
    size_t ip_address_count = 0;
    uint16_t port = 0;
    Text device_identifier,public_key,source_version;
    // Explicit opt-in only: this does not configure or validate AP WPA3 support.
    SessionSecurityField session_security;
};

struct AvailabilityGroup {
    bool present = false;
    bool has_available = false;
    bool available = false;
    Text identifier;
};
struct Availability {
    AvailabilityGroup wired,wireless,theme_assets;
};
struct TransportIdentifiers {
    bool has_bluetooth = false;
    BluetoothAddress bluetooth_address;
    Text bluetooth_identifier;
    Text usb_identifier;
};

namespace detail {
inline bool hex(uint8_t c) {
    return (c>='0' && c<='9') || (c>='a' && c<='f') || (c>='A' && c<='F');
}
inline uint8_t nibble(uint8_t c) {
    return c<='9'?uint8_t(c-'0'):c<='F'?uint8_t(c-'A'+10):uint8_t(c-'a'+10);
}
inline bool utf8(Text t,size_t maximum,bool empty=false) {
    if (t.size>maximum || (!t.size && !empty) || (!t.data && t.size)) return false;
    const auto *p=reinterpret_cast<const uint8_t *>(t.data);
    size_t i=0;
    while (i<t.size) {
        uint8_t c=p[i++];
        if (!c) return false;
        if (c<0x80) continue;
        unsigned count; uint32_t code,minimum;
        if (c>=0xc2 && c<=0xdf) { count=1; code=c&0x1f; minimum=0x80; }
        else if (c>=0xe0 && c<=0xef) { count=2; code=c&0x0f; minimum=0x800; }
        else if (c>=0xf0 && c<=0xf4) { count=3; code=c&7; minimum=0x10000; }
        else return false;
        if (count>t.size-i) return false;
        while (count--) {
            uint8_t tail=p[i++];
            if ((tail&0xc0)!=0x80) return false;
            code=(code<<6)|(tail&0x3f);
        }
        if (code<minimum || code>0x10ffff || (code>=0xd800 && code<=0xdfff)) return false;
    }
    return true;
}
inline bool same(Text a,Text b) {
    return a.size==b.size && (!a.size || !memcmp(a.data,b.data,a.size));
}
inline bool address(const BluetoothAddress &a) {
    uint8_t nonzero=0,nonff=0;
    for (uint8_t byte:a.bytes) { nonzero|=byte; nonff|=uint8_t(byte^0xff); }
    return nonzero && nonff;
}
inline bool ipv4(Text t) {
    if (!t.data || !t.size || t.size>15) return false;
    size_t i=0;
    for (unsigned part=0;part<4;++part) {
        size_t start=i; unsigned value=0;
        while (i<t.size && t.data[i]>='0' && t.data[i]<='9') {
            value=value*10+unsigned(t.data[i++]-'0');
            if (i-start>3 || value>255) return false;
        }
        if (i==start) return false;
        if (part==3) return i==t.size;
        if (i==t.size || t.data[i++]!='.') return false;
    }
    return false;
}
inline bool ip(Text t) {
    if (!t.data || !t.size || t.size>ip_text_limit) return false;
    if (!memchr(t.data,':',t.size)) return ipv4(t);
    size_t i=0; unsigned groups=0; bool compressed=false;
    if (t.data[0]==':') {
        if (t.size<2 || t.data[1]!=':') return false;
        compressed=true; i=2;
        if (i==t.size) return true;
    }
    while (i<t.size) {
        size_t start=i;
        while (i<t.size && t.data[i]!=':') ++i;
        Text part(t.data+start,i-start);
        if (memchr(part.data,'.',part.size)) {
            if (i!=t.size || !ipv4(part)) return false;
            groups+=2;
        } else {
            if (!part.size || part.size>4) return false;
            for (size_t n=0;n<part.size;++n) if (!hex(uint8_t(part.data[n]))) return false;
            ++groups;
        }
        if (groups>8) return false;
        if (i==t.size) break;
        if (++i==t.size) return false;
        if (t.data[i]==':') {
            if (compressed) return false;
            compressed=true;
            if (++i==t.size) break;
        }
    }
    return compressed?groups<8:groups==8;
}
inline bool ap(const AccessPoint &a) {
    if (!utf8(a.ssid,ssid_limit) || !a.channel) return false;
    if (a.security==CredentialsSecurity::Open)
        return !a.passphrase.size && utf8(a.passphrase,passphrase_limit,true);
    return a.security==CredentialsSecurity::Wpa2 && a.passphrase.size>=8 &&
        utf8(a.passphrase,passphrase_limit);
}
inline bool identity(const Identification &i) {
    const Text values[]={i.product_name,i.model,i.manufacturer,i.serial,i.firmware,i.hardware};
    for (Text value:values) if (!utf8(value,identity_text_limit)) return false;
    if (!address(i.bluetooth_address) || !utf8(i.language,15)) return false;
    for (size_t n=0;n<i.language.size;++n) {
        char c=i.language.data[n];
        if (!((c>='a' && c<='z') || (c>='A' && c<='Z') || c=='-' ||
              (c>='0' && c<='9'))) return false;
    }
    return true;
}
inline bool receiver(const Receiver &r,const AccessPoint &a) {
    if (!r.ip_addresses || !r.ip_address_count || r.ip_address_count>ip_address_limit || !r.port ||
        !utf8(r.device_identifier,identity_text_limit) || !utf8(r.public_key,64) ||
        r.public_key.size!=64 || !utf8(r.source_version,32)) return false;
    for (size_t n=0;n<r.public_key.size;++n) if (!hex(uint8_t(r.public_key.data[n]))) return false;
    for (size_t n=0;n<r.ip_address_count;++n) {
        if (!ip(r.ip_addresses[n])) return false;
        for (size_t before=0;before<n;++before)
            if (same(r.ip_addresses[n],r.ip_addresses[before])) return false;
    }
    if (r.session_security.present) {
        if (a.security==CredentialsSecurity::Open) return false;
        if (r.session_security.value!=StartSessionSecurity::Wpa3Transition &&
            r.session_security.value!=StartSessionSecurity::Wpa3Only) return false;
    }
    return true;
}
template<size_t N> inline bool reject(Body<N> &out) {
    // Body has no public invalidate/reset method; a null nonempty payload is
    // its existing fail-closed path. Never expose an old valid result on failure.
    out.add(0,nullptr,1); return false;
}
template<size_t N> inline bool text(Body<N> &out,uint16_t id,Text value) {
    if (value.size>identifier_limit || (!value.data && value.size)) return reject(out);
    char terminated[identifier_limit+1];
    if (value.size) memcpy(terminated,value.data,value.size);
    terminated[value.size]=0;
    return out.add(id,terminated,value.size+1);
}

class UniqueParameters {
    Parameters cursor;
    uint16_t seen[parameter_limit];
    size_t count=0;
    bool valid=true;
public:
    UniqueParameters(const uint8_t *data,size_t size):cursor(data,size) {}
    bool next(Parameter &out) {
        if (!valid || !cursor.next(out)) return false;
        if (count==parameter_limit) { valid=false; return false; }
        for (size_t n=0;n<count;++n) if (seen[n]==out.id) { valid=false; return false; }
        seen[count++]=out.id; return true;
    }
    bool complete() const { return valid && cursor.complete(); }
};
inline bool wire_text(const Parameter &p,size_t maximum,Text &out) {
    if (!p.size || p.size-1>maximum || p.data[p.size-1]) return false;
    Text candidate(reinterpret_cast<const char *>(p.data),p.size-1);
    if (!utf8(candidate,maximum)) return false;
    out=candidate; return true;
}
inline bool boolean(const Parameter &p,bool &out) {
    if (p.size!=1 || p.data[0]>1) return false;
    out=p.data[0]!=0; return true;
}
inline bool availability_group(const Parameter &group,bool with_identifier,AvailabilityGroup &out) {
    UniqueParameters cursor(group.data,group.size); Parameter p;
    AvailabilityGroup value; value.present=true;
    while (cursor.next(p)) {
        if (p.id==0) {
            if (!boolean(p,value.available)) return false;
            value.has_available=true;
        } else if (p.id==1 && with_identifier) {
            if (!wire_text(p,identifier_limit,value.identifier)) return false;
        }
    }
    if (!cursor.complete()) return false;
    out=value; return true;
}
inline bool mac(Text value,BluetoothAddress &out) {
    if (value.size!=17) return false;
    BluetoothAddress candidate;
    for (size_t n=0;n<6;++n) {
        size_t pos=n*3;
        uint8_t high=uint8_t(value.data[pos]),low=uint8_t(value.data[pos+1]);
        if (!hex(high) || !hex(low) || (n<5 && value.data[pos+2]!=':')) return false;
        candidate.bytes[n]=uint8_t((nibble(high)<<4)|nibble(low));
    }
    if (!address(candidate)) return false;
    out=candidate; return true;
}
} // namespace detail

// Builders replace out. On any input/capacity failure they return false and
// leave out.ok()==false; callers must never transmit the partial result.
template<size_t N> bool build_identification(Body<N> &out,const Identification &i,const AccessPoint &a) {
    out=Body<N>();
    if (!detail::identity(i) || !detail::ap(a)) return detail::reject(out);
    detail::text(out,0,i.product_name); detail::text(out,1,i.model);
    detail::text(out,2,i.manufacturer); detail::text(out,3,i.serial);
    detail::text(out,4,i.firmware); detail::text(out,5,i.hardware);
    // Match the existing consumed control notifications. No EA, location,
    // vehicle-status, USB transport, or file-transfer capabilities are promised.
    const uint16_t sent[]={0xaa01,0xaa03,0x5000,0x5002,0x5200,0x5203,0xae00,0xae02,
        0x4157,0x4159,0x4154,0x4156,0x4301,0x5703};
    const uint16_t received[]={0xaa00,0xaa02,0xaa04,0xaa05,0x5001,0x5201,0x5202,
        0xae01,0x4158,0x4155,0x4300,0x4e0d,0x4e0e,0x5702};
    uint16_t selected[14]; size_t count=0;
    for (uint16_t id:sent) if (i.route_guidance || (id!=0x5200 && id!=0x5203)) selected[count++]=id;
    out.list(6,selected,count); count=0;
    for (uint16_t id:received) if (i.route_guidance || (id!=0x5201 && id!=0x5202)) selected[count++]=id;
    out.list(7,selected,count);
    out.u8(8,0); out.u16(9,20);
    detail::text(out,12,i.language); detail::text(out,13,i.language);
    Body<64> bluetooth;
    bluetooth.u16(0,0); bluetooth.text(1,"blue"); bluetooth.add(2,nullptr,0);
    bluetooth.add(3,i.bluetooth_address.bytes,6); bluetooth.text(4,"blue"); bluetooth.add(5,nullptr,0);
    out.group(17,bluetooth);
    Body<72> wifi;
    wifi.u16(0,1); detail::text(wifi,1,a.ssid); wifi.add(2,nullptr,0);
    wifi.u16(3,1); wifi.add(4,nullptr,0); wifi.add(5,nullptr,0);
    out.group(24,wifi);
    if (i.route_guidance) {
        Body<64> route;
        route.u16(0,42); route.text(1,"RouteGuidance"); route.u16(2,64);
        route.u16(4,64); route.u16(6,8); out.group(30,route);
    }
    return out.ok();
}

template<size_t N> bool build_credentials(Body<N> &out,const AccessPoint &a) {
    out=Body<N>();
    if (!detail::ap(a)) return detail::reject(out);
    detail::text(out,1,a.ssid); detail::text(out,2,a.passphrase);
    out.u8(3,static_cast<uint8_t>(a.security)); out.u8(4,a.channel);
    return out.ok();
}

template<size_t N> bool build_start_session(Body<N> &out,const AccessPoint &a,const Receiver &r) {
    out=Body<N>();
    if (!detail::ap(a) || !detail::receiver(r,a)) return detail::reject(out);
    Body<320> wireless;
    detail::text(wireless,0,a.ssid); detail::text(wireless,1,a.passphrase);
    wireless.u8(2,a.channel);
    for (size_t n=0;n<r.ip_address_count;++n) detail::text(wireless,3,r.ip_addresses[n]);
    if (r.session_security.present) wireless.u8(4,static_cast<uint8_t>(r.session_security.value));
    out.group(1,wireless); out.u32(2,r.port);
    detail::text(out,3,r.device_identifier); detail::text(out,4,r.public_key);
    detail::text(out,5,r.source_version);
    return out.ok();
}

// Empty/absent availability groups are valid but never imply availability.
// Unknown extensions are skipped after bounded TLV/uniqueness validation.
// All parsers clear out on failure and borrow any returned text from body.
inline bool parse_availability(const uint8_t *body,size_t size,Availability &out) {
    out=Availability();
    if (size>notification_limit) return false;
    detail::UniqueParameters cursor(body,size); Parameter p; Availability value;
    while (cursor.next(p)) {
        AvailabilityGroup *group=p.id==0?&value.wired:p.id==1?&value.wireless:
            p.id==2?&value.theme_assets:nullptr;
        if (group && !detail::availability_group(p,p.id!=2,*group)) return false;
    }
    if (!cursor.complete()) return false;
    out=value; return true;
}
inline bool parse_wireless_update(const uint8_t *body,size_t size,bool &out) {
    out=false;
    if (size>notification_limit) return false;
    detail::UniqueParameters cursor(body,size); Parameter p; bool value=false,found=false;
    while (cursor.next(p)) {
        if (p.id==0) {
            if (!detail::boolean(p,value)) return false;
            found=true;
        }
    }
    if (!cursor.complete() || !found) return false;
    out=value; return true;
}
inline bool parse_transport_identifiers(const uint8_t *body,size_t size,TransportIdentifiers &out) {
    out=TransportIdentifiers();
    if (size>notification_limit) return false;
    detail::UniqueParameters cursor(body,size); Parameter p; TransportIdentifiers value;
    while (cursor.next(p)) {
        if (p.id==0) {
            if (!detail::wire_text(p,17,value.bluetooth_identifier) ||
                !detail::mac(value.bluetooth_identifier,value.bluetooth_address)) return false;
            value.has_bluetooth=true;
        } else if (p.id==1) {
            if (!detail::wire_text(p,identifier_limit,value.usb_identifier)) return false;
        }
    }
    if (!cursor.complete()) return false;
    out=value; return true;
}

}} // namespace iap2::wireless
