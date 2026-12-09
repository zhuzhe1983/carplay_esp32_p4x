#include "iap2_wireless_params.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#include <vector>

using iap2::Body;
using iap2::Parameter;
using iap2::Parameters;
using namespace iap2::wireless;

static void check(bool condition,int line) {
    if (!condition) { fprintf(stderr,"wireless iAP2 check failed at line %d\n",line); exit(1); }
}
#define CHECK(condition) check(bool(condition),__LINE__)

// Test-only synthetic identities and RFC 5737/3849 documentation addresses.
// No real phone, AP, authentication data, or hardware is used.
static AccessPoint access_point() {
    AccessPoint a;
    a.ssid=literal("AP"); a.passphrase=literal("12345678"); a.channel=6;
    return a;
}
static Identification identification() {
    Identification i;
    i.product_name=literal("Test Product"); i.model=literal("Model");
    i.manufacturer=literal("Maker"); i.serial=literal("SERIAL");
    i.firmware=literal("1.0"); i.hardware=literal("A");
    const uint8_t address[]={0x02,0x11,0x22,0x33,0x44,0x55};
    memcpy(i.bluetooth_address.bytes,address,sizeof(address));
    return i;
}
static Receiver receiver() {
    static const Text addresses[]={literal("192.0.2.1")};
    Receiver r; r.ip_addresses=addresses; r.ip_address_count=1; r.port=7000;
    r.device_identifier=literal("RX");
    r.public_key=literal("0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef");
    r.source_version=literal("1.0"); return r;
}
static Text view(const std::string &value) { return Text(value.data(),value.size()); }
static std::vector<uint8_t> hex(const char *value) {
    std::vector<uint8_t> bytes;
    unsigned byte=0,count=0;
    while (*value) {
        char c=*value++;
        if (c==' ' || c=='\n') continue;
        unsigned digit;
        if (c>='0' && c<='9') digit=unsigned(c-'0');
        else if (c>='a' && c<='f') digit=unsigned(c-'a'+10);
        else if (c>='A' && c<='F') digit=unsigned(c-'A'+10);
        else { CHECK(false); return bytes; }
        byte=byte*16+digit;
        if (++count==2) { bytes.push_back(uint8_t(byte)); byte=count=0; }
    }
    CHECK(count==0); return bytes;
}
template<size_t N> static void exact(const Body<N> &body,const char *expected) {
    auto bytes=hex(expected);
    CHECK(body.ok() && body.size()==bytes.size());
    CHECK(!memcmp(body.data(),bytes.data(),bytes.size()));
}
static std::vector<Parameter> fields(const uint8_t *data,size_t size) {
    std::vector<Parameter> result; Parameters cursor(data,size); Parameter p;
    while (cursor.next(p)) result.push_back(p);
    CHECK(cursor.complete()); return result;
}
template<size_t N> static std::vector<Parameter> fields(const Body<N> &body) {
    CHECK(body.ok()); return fields(body.data(),body.size());
}
static Parameter field(const std::vector<Parameter> &params,uint16_t id) {
    Parameter value={}; size_t count=0;
    for (Parameter p:params) if (p.id==id) { value=p; ++count; }
    CHECK(count==1); return value;
}
static bool has(const std::vector<Parameter> &params,uint16_t id) {
    for (Parameter p:params) if (p.id==id) return true;
    return false;
}
static bool contains_message(const Parameter &list,uint16_t id) {
    CHECK(list.size%2==0);
    for (size_t n=0;n<list.size;n+=2)
        if ((uint16_t(list.data[n])<<8|list.data[n+1])==id) return true;
    return false;
}
static bool text_is(Parameter p,Text expected) {
    return p.size==expected.size+1 && !p.data[p.size-1] &&
        (!expected.size || !memcmp(p.data,expected.data,expected.size));
}

static void golden_credentials() {
    Body<30> body;
    CHECK(build_credentials(body,access_point()));
    // Independently written wire vector: SSID/passphrase strings include NUL;
    // each big-endian length includes the four-byte parameter header.
    exact(body,
        "00070001 415000"
        "000d0002 313233343536373800"
        "00050003 02"
        "00050004 06");
    Body<29> short_body;
    CHECK(!build_credentials(short_body,access_point()) && !short_body.ok());
    Body<1> tiny;
    CHECK(!build_credentials(tiny,access_point()) && !tiny.ok());

    auto a=access_point(); a.security=CredentialsSecurity::Open; a.passphrase=Text();
    Body<22> open;
    CHECK(build_credentials(open,a));
    exact(open,"00070001 415000 00050002 00 00050003 00 00050004 06");
    a.passphrase=literal("unexpected");
    CHECK(!build_credentials(body,a) && !body.ok());
    a=access_point(); a.channel=0;
    CHECK(!build_credentials(body,a) && !body.ok());
    a=access_point(); a.security=static_cast<CredentialsSecurity>(3);
    CHECK(!build_credentials(body,a) && !body.ok());
    a=access_point(); a.passphrase=literal("1234567");
    CHECK(!build_credentials(body,a) && !body.ok());
    // A successful rebuild replaces a prior failure and never appends fields.
    CHECK(build_credentials(body,access_point()) && body.size()==30);
    CHECK(build_credentials(body,access_point()) && body.size()==30);
}

static void golden_start_session() {
    auto a=access_point(); auto r=receiver(); Body<256> body;
    CHECK(build_start_session(body,a,r));
    auto all=fields(body);
    CHECK(all.size()==5 && all[0].id==1 && all[1].id==2 && all[2].id==3 &&
        all[3].id==4 && all[4].id==5 && !has(all,0));
    auto wireless=field(all,1);
    // Independent golden for the entire group-1 TLV; WPA2 does not invent a
    // 0x4301 security value by copying the 0x5703 value 2.
    auto expected=hex(
        "002b0001"
        "00070000 415000"
        "000d0001 313233343536373800"
        "00050002 06"
        "000e0003 3139322e302e322e3100");
    CHECK(body.size()>=expected.size() && !memcmp(body.data(),expected.data(),expected.size()));
    auto nested=fields(wireless.data,wireless.size);
    CHECK(nested.size()==4 && !has(nested,4));
    auto port=field(all,2); const uint8_t port_bytes[]={0,0,0x1b,0x58};
    CHECK(port.size==4 && !memcmp(port.data,port_bytes,4));
    CHECK(text_is(field(all,3),r.device_identifier));
    CHECK(text_is(field(all,4),r.public_key));
    CHECK(text_is(field(all,5),r.source_version));

    Body<135> exact_capacity;
    CHECK(build_start_session(exact_capacity,a,r) && exact_capacity.size()==135);
    Body<134> too_small;
    CHECK(!build_start_session(too_small,a,r) && !too_small.ok());
    r.session_security.present=true;
    r.session_security.value=StartSessionSecurity::Wpa3Transition;
    CHECK(build_start_session(body,a,r));
    all=fields(body); wireless=field(all,1); nested=fields(wireless.data,wireless.size);
    auto security=field(nested,4);
    CHECK(security.size==1 && security.data[0]==3);
    r.session_security.value=StartSessionSecurity::Wpa3Only;
    CHECK(build_start_session(body,a,r));
    r.session_security.value=static_cast<StartSessionSecurity>(2);
    CHECK(!build_start_session(body,a,r) && !body.ok());

    static const Text addresses[]={literal("192.0.2.1"),literal("2001:db8::1")};
    r=receiver(); r.ip_addresses=addresses; r.ip_address_count=2;
    CHECK(build_start_session(body,a,r));
    all=fields(body); wireless=field(all,1); nested=fields(wireless.data,wireless.size);
    size_t address_count=0;
    for (Parameter p:nested) if (p.id==3) CHECK(text_is(p,addresses[address_count++]));
    CHECK(address_count==2);

    static const Text duplicate[]={literal("192.0.2.1"),literal("192.0.2.1")};
    r.ip_addresses=duplicate;
    CHECK(!build_start_session(body,a,r) && !body.ok());
    r=receiver(); r.port=0; CHECK(!build_start_session(body,a,r));
    r=receiver(); r.public_key=literal("not-a-key"); CHECK(!build_start_session(body,a,r));
    std::string bad_key(64,'g'); r=receiver(); r.public_key=view(bad_key);
    CHECK(!build_start_session(body,a,r));
    r=receiver(); r.ip_address_count=0; CHECK(!build_start_session(body,a,r));
    r=receiver(); r.ip_address_count=ip_address_limit+1; CHECK(!build_start_session(body,a,r));
    r=receiver(); r.ip_addresses=nullptr; CHECK(!build_start_session(body,a,r));

    const char *valid_ips[]={"255.255.255.255","::","::1","2001:db8::","1:2:3:4:5:6:7:8",
        "::ffff:192.0.2.1","1:2:3:4:5:6:192.0.2.1"};
    for (const char *value:valid_ips) {
        Text address(value,strlen(value)); r=receiver(); r.ip_addresses=&address;
        CHECK(build_start_session(body,a,r));
    }
    const char *invalid_ips[]={"256.0.0.1","1.2.3","1.2.3.4.5","1..2.3","host.local",
        "1:2:3",":::1","1::2::3","1:2:3:4:5:6:7:8::","1:2:3:4:5:6:7:8:9",
        "fe80::1%en0","::ffff:192.0.2.256","12345::1","1:2:3:4:5:6:192.0.2.1:7"};
    for (const char *value:invalid_ips) {
        Text address(value,strlen(value)); r=receiver(); r.ip_addresses=&address;
        CHECK(!build_start_session(body,a,r) && !body.ok());
    }
}

static void identification_profile() {
    auto i=identification(); auto a=access_point(); Body<> body;
    CHECK(build_identification(body,i,a));
    auto all=fields(body);
    const uint16_t order[]={0,1,2,3,4,5,6,7,8,9,12,13,17,24};
    CHECK(all.size()==sizeof(order)/sizeof(*order));
    for (size_t n=0;n<all.size();++n) CHECK(all[n].id==order[n]);
    const Text identity_values[]={i.product_name,i.model,i.manufacturer,i.serial,i.firmware,i.hardware};
    for (size_t n=0;n<6;++n) CHECK(text_is(field(all,uint16_t(n)),identity_values[n]));
    CHECK(text_is(field(all,12),i.language) && text_is(field(all,13),i.language));
    CHECK(field(all,8).size==1 && field(all,8).data[0]==0);
    CHECK(!has(all,10) && !has(all,16) && !has(all,22) && !has(all,30));
    auto sent=field(all,6),received=field(all,7);
    // Independently specified minimal control sets; no EA or file-transfer IDs.
    auto sent_bytes=hex("aa01 aa03 5000 5002 ae00 ae02 4157 4159 4154 4156 4301 5703");
    auto received_bytes=hex("aa00 aa02 aa04 aa05 5001 ae01 4158 4155 4300 4e0d 4e0e 5702");
    CHECK(sent.size==sent_bytes.size() && !memcmp(sent.data,sent_bytes.data(),sent.size));
    CHECK(received.size==received_bytes.size() && !memcmp(received.data,received_bytes.data(),received.size));
    CHECK(!contains_message(received,0xea00) && !contains_message(received,0xea01));
    CHECK(!contains_message(sent,0xae03) && !contains_message(sent,0x5200));
    auto bluetooth=field(all,17); auto bt=fields(bluetooth.data,bluetooth.size);
    CHECK(bt.size()==6 && text_is(field(bt,1),literal("blue")) && text_is(field(bt,4),literal("blue")));
    CHECK(field(bt,0).size==2 && iap2::be16(field(bt,0).data)==0);
    CHECK(field(bt,2).size==0 && field(bt,5).size==0);
    CHECK(field(bt,3).size==6 && !memcmp(field(bt,3).data,i.bluetooth_address.bytes,6));
    auto wifi=field(all,24); auto wi=fields(wifi.data,wifi.size);
    CHECK(wi.size()==6 && iap2::be16(field(wi,0).data)==1 && iap2::be16(field(wi,3).data)==1);
    CHECK(text_is(field(wi,1),a.ssid));
    CHECK(field(wi,2).size==0 && field(wi,4).size==0 && field(wi,5).size==0);

    i.route_guidance=true;
    CHECK(build_identification(body,i,a)); all=fields(body);
    CHECK(contains_message(field(all,6),0x5200) && contains_message(field(all,6),0x5203));
    CHECK(contains_message(field(all,7),0x5201) && contains_message(field(all,7),0x5202));
    auto route=field(all,30); auto guidance=fields(route.data,route.size);
    CHECK(iap2::be16(field(guidance,0).data)==42);
    CHECK(text_is(field(guidance,1),literal("RouteGuidance")));
    CHECK(iap2::be16(field(guidance,2).data)==64 && iap2::be16(field(guidance,4).data)==64);
    CHECK(iap2::be16(field(guidance,6).data)==8);
    Body<64> tiny;
    CHECK(!build_identification(tiny,i,a) && !tiny.ok());
    memset(i.bluetooth_address.bytes,0,6); CHECK(!build_identification(body,i,a) && !body.ok());
    memset(i.bluetooth_address.bytes,0xff,6); CHECK(!build_identification(body,i,a));
    i=identification(); i.language=literal("en\n"); CHECK(!build_identification(body,i,a));
    i=identification(); i.product_name=Text(); CHECK(!build_identification(body,i,a));
}

static void text_boundaries() {
    auto a=access_point(); Body<512> body;
    // This view ends at an allocation boundary: text() must not call strlen.
    char counted[2]={'A','P'}; a.ssid=Text(counted,sizeof(counted));
    CHECK(build_credentials(body,a));
    CHECK(text_is(field(fields(body),1),Text(counted,2)));
    std::string ssid(32,'A'); a.ssid=view(ssid); CHECK(build_credentials(body,a));
    ssid.push_back('A'); a.ssid=view(ssid); CHECK(!build_credentials(body,a) && !body.ok());
    ssid.clear(); for (unsigned n=0;n<16;++n) ssid+="\xc3\xa9";
    a.ssid=view(ssid); CHECK(build_credentials(body,a));
    ssid+="\xc3\xa9"; a.ssid=view(ssid); CHECK(!build_credentials(body,a));
    ssid.clear(); for (unsigned n=0;n<8;++n) ssid+="\xf4\x8f\xbf\xbf";
    a.ssid=view(ssid); CHECK(build_credentials(body,a));
    const char embedded[]={'A',0,'P'}; a.ssid=Text(embedded,sizeof(embedded));
    CHECK(!build_credentials(body,a));
    const char *bad_utf8[]={"\xc0\xaf","\x80","\xed\xa0\x80","\xf4\x90\x80\x80","\xe2\x82","\xf5\x80\x80\x80"};
    for (const char *value:bad_utf8) {
        a.ssid=Text(value,strlen(value)); CHECK(!build_credentials(body,a) && !body.ok());
    }
    a=access_point(); a.ssid=Text(nullptr,1); CHECK(!build_credentials(body,a));
    a=access_point(); std::string passphrase(63,'x'); a.passphrase=view(passphrase);
    CHECK(build_credentials(body,a));
    passphrase.push_back('x'); a.passphrase=view(passphrase); CHECK(!build_credentials(body,a));

    auto i=identification(); std::string name(64,'x'); i.product_name=view(name); a=access_point();
    CHECK(build_identification(body,i,a));
    name.push_back('x'); i.product_name=view(name); CHECK(!build_identification(body,i,a));
}

static void maximum_output_bounds() {
    // Exercise all bounded scratch bodies at once, including four longest
    // valid IPv6 texts, rather than assuming that individually valid fields fit.
    auto a=access_point(); std::string ssid(32,'s'),passphrase(63,'p');
    a.ssid=view(ssid); a.passphrase=view(passphrase);
    auto r=receiver();
    static const Text addresses[]={
        literal("ffff:ffff:ffff:ffff:ffff:ffff:255.255.255.251"),
        literal("ffff:ffff:ffff:ffff:ffff:ffff:255.255.255.252"),
        literal("ffff:ffff:ffff:ffff:ffff:ffff:255.255.255.253"),
        literal("ffff:ffff:ffff:ffff:ffff:ffff:255.255.255.254")};
    std::string identifier(64,'i'),version(32,'v');
    r.ip_addresses=addresses; r.ip_address_count=4;
    r.device_identifier=view(identifier); r.source_version=view(version);
    r.session_security.present=true;
    Body<502> exact_capacity;
    CHECK(build_start_session(exact_capacity,a,r) && exact_capacity.size()==502);
    Body<501> too_small;
    CHECK(!build_start_session(too_small,a,r) && !too_small.ok());

    auto i=identification(); std::string identity(64,'i');
    i.product_name=i.model=i.manufacturer=i.serial=i.firmware=i.hardware=view(identity);
    i.language=literal("en-abcdefghijkl"); i.route_guidance=true;
    Body<686> identification_capacity;
    CHECK(build_identification(identification_capacity,i,a) && identification_capacity.size()==686);
    Body<685> identification_short;
    CHECK(!build_identification(identification_short,i,a) && !identification_short.ok());
    // Invalid huge counts are rejected before a helper reads the pointed data.
    a.ssid=Text("x",size_t(-1));
    CHECK(!build_credentials(exact_capacity,a) && !exact_capacity.ok());
}

static void availability_parsing() {
    auto bytes=hex("00090000 00050000 00 00090001 00050000 01 00090002 00050000 01");
    Availability out;
    CHECK(parse_availability(bytes.data(),bytes.size(),out));
    CHECK(out.wired.present && out.wired.has_available && !out.wired.available);
    CHECK(out.wireless.present && out.wireless.has_available && out.wireless.available);
    CHECK(out.theme_assets.present && out.theme_assets.has_available && out.theme_assets.available);
    bytes=hex("00040001");
    CHECK(parse_availability(bytes.data(),bytes.size(),out));
    CHECK(out.wireless.present && !out.wireless.has_available && !out.wireless.available);
    CHECK(parse_availability(nullptr,0,out) && !out.wireless.present);

    const char *malformed[]={
        "00090001 00050000 02", // Invalid bool.
        "00080001 00040000", // Bool with zero payload bytes.
        "000e0001 00050000 01 00050000 00", // Duplicate nested bool.
        "00090001 00050000 01 00090001 00050000 00", // Duplicate group.
        "000a0001 00050000 01 00", // Malformed nested tail.
        "00090001 00060000 01", // Nested length runs past group.
        "00090001 00030000 01", // Nested length under four.
        "00090001 00050000 01 00", // Malformed outer tail.
        "000b0001 00070001 414243", // Identifier without wire NUL.
        "000c0001 00080001 41004200", // Embedded NUL.
        "000a0001 00060001 c000", // Invalid UTF-8.
        "000c0001 00040063 00040063", // Duplicate unknown nested extension.
        "00040063 00040063", // Duplicate unknown top-level extension.
    };
    for (const char *value:malformed) {
        bytes=hex(value); out.wireless.available=true; out.wireless.present=true;
        CHECK(!parse_availability(bytes.data(),bytes.size(),out));
        CHECK(!out.wireless.present && !out.wireless.available);
    }
    bytes=hex("00100001 00050000 01 00070001 494400");
    CHECK(parse_availability(bytes.data(),bytes.size(),out) && out.wireless.available);
    CHECK(out.wireless.identifier.size==2 && !memcmp(out.wireless.identifier.data,"ID",2));
    for (size_t length=1;length<bytes.size();++length) {
        CHECK(!parse_availability(bytes.data(),length,out) && !out.wireless.present);
    }
    bytes=hex("00090001 00050000 01 00050063 ff"); // Unknown well-framed field.
    CHECK(parse_availability(bytes.data(),bytes.size(),out) && out.wireless.available);
    CHECK(!parse_availability(nullptr,5,out));
    CHECK(!parse_availability(nullptr,notification_limit+1,out));
    Body<256> many;
    for (unsigned n=0;n<=parameter_limit;++n) CHECK(many.add(uint16_t(100+n),nullptr,0));
    CHECK(!parse_availability(many.data(),many.size(),out));
}

static void notification_parsing() {
    bool available=true;
    auto bytes=hex("00050000 01");
    CHECK(parse_wireless_update(bytes.data(),bytes.size(),available) && available);
    bytes=hex("00050000 00");
    CHECK(parse_wireless_update(bytes.data(),bytes.size(),available) && !available);
    const char *bad_updates[]={"00050000 02","00060000 0001","00050000 01 00050000 00",
        "00050000 01 ff","00040001"};
    for (const char *value:bad_updates) {
        bytes=hex(value); available=true;
        CHECK(!parse_wireless_update(bytes.data(),bytes.size(),available) && !available);
    }
    CHECK(!parse_wireless_update(nullptr,0,available));
    CHECK(!parse_wireless_update(nullptr,8,available));

    TransportIdentifiers out;
    bytes=hex("00160000 30323a31313a32323a33333a34343a353500 000b0001 5553422d494400");
    CHECK(parse_transport_identifiers(bytes.data(),bytes.size(),out) && out.has_bluetooth);
    auto i=identification();
    CHECK(!memcmp(out.bluetooth_address.bytes,i.bluetooth_address.bytes,6));
    CHECK(out.bluetooth_identifier.size==17 && out.usb_identifier.size==6);
    CHECK(!memcmp(out.usb_identifier.data,"USB-ID",6));
    CHECK(parse_transport_identifiers(nullptr,0,out) && !out.has_bluetooth && !out.usb_identifier.size);
    const char *bad_identifiers[]={
        "00160000 30323a31313a32323a33333a34343a355a00", // Non-hex address.
        "00160000 30322d31313a32323a33333a34343a353500", // Wrong separator.
        "00160000 30303a30303a30303a30303a30303a303000", // Zero address.
        "00160000 66663a66663a66663a66663a66663a666600", // All-ones address.
        "00080001 55534200 00080001 55534200", // Duplicate USB id.
        "00070001 555342", // Missing NUL.
        "00080001 55004200", // Embedded NUL.
        "00080001 55534200 ff", // Malformed tail.
        "00070001 c0af00", // Overlong UTF-8.
    };
    for (const char *value:bad_identifiers) {
        bytes=hex(value); out.has_bluetooth=true; out.usb_identifier=literal("stale");
        CHECK(!parse_transport_identifiers(bytes.data(),bytes.size(),out));
        CHECK(!out.has_bluetooth && !out.usb_identifier.size);
    }
    CHECK(!parse_transport_identifiers(nullptr,8,out));
    Body<256> identifier; std::string longest(identifier_limit,'x');
    CHECK(identifier.text(1,longest.c_str()));
    CHECK(parse_transport_identifiers(identifier.data(),identifier.size(),out));
    CHECK(out.usb_identifier.size==identifier_limit);
    Body<256> overlong; longest.push_back('x'); CHECK(overlong.text(1,longest.c_str()));
    CHECK(!parse_transport_identifiers(overlong.data(),overlong.size(),out));
}

int main() {
    golden_credentials(); golden_start_session(); identification_profile();
    text_boundaries(); maximum_output_bounds(); availability_parsing(); notification_parsing();
    puts("wireless iAP2 helper tests passed");
    return 0;
}
