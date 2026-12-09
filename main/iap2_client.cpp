#include "bsp/board_config.h"
// SPDX-License-Identifier: GPL-3.0-or-later
// Wired identity and authentication order follow local DiPlay-Android-public.
#include "iap2_client.h"
#include "usb_probe.h"
#include "core/iap2_params.h"
#include "core/iap2_auth_state.h"
#include "app_session.h"
#include "airplay_service.h"
#include "mux_channels.h"
#include "ncm_host.h"
#if CONFIG_COREP4X_WIRELESS_CARPLAY
#include "core/iap2_wireless_params.h"
#include "corep4x_network.h"
#include "usb_bt_host.h"
#include "lwip/inet.h"
#endif

#include <stdio.h>
#include <initializer_list>
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_mac.h"
#include "mbedtls/platform_util.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
extern "C" {
#include "vendor/iap2_core.h"
#include "airplay_identity_port.h"



#include "auth_port.h"
}

namespace {
constexpr char tag[]="IAP2";
uint64_t now() { return uint64_t(esp_timer_get_time()/1000); }
struct Client {
    const Iap2Transport &transport;
    const Iap2ClientOptions *options;
    explicit Client(const Iap2Transport &t,const Iap2ClientOptions *o):transport(t),options(o) {}
    bool wireless() const { return options && options->mode!=Iap2ClientMode::Wired; }
    void notify(Iap2ClientEvent e) { if(options && options->event) options->event(options->context,e); }
    void session_event(cp_event e) { if(!wireless()) tab5_session_post(epoch,e); }
#if CONFIG_COREP4X_WIRELESS_CARPLAY
    corep4x_network_ap_info ap={};
    unsigned credential_sends=0;
    iap2::wireless::AccessPoint access_point() {
        iap2::wireless::AccessPoint a;
        a.ssid={ap.ssid,ap.ssid_length}; a.passphrase={ap.password,strlen(ap.password)};
        a.channel=ap.channel; a.security=iap2::wireless::CredentialsSecurity::Wpa2; return a;
    }
    bool read_ap() {
        if(corep4x_network_get_ap_info(&ap)!=ESP_OK || !ap.ready || ap.authmode!=WIFI_AUTH_WPA2_PSK) {
            fail("wireless_AP_not_ready"); return false;
        }
        return true;
    }
    void credentials() {
        if(!identified || !authenticated) { fail("credentials_before_authentication"); return; }
        if(credential_sends>=4) return;
        if(!read_ap()) return;
        iap2::Body<256> b;
        if(!iap2::wireless::build_credentials(b,access_point())) { fail("wireless_credentials_invalid"); return; }
        if(send(0x5703,b)) { ++credential_sends; notify(Iap2ClientEvent::CredentialsSent); ESP_LOGI(tag,"WIFI_CONFIGURATION_SENT count=%u",credential_sends); }
    }
    void wireless_identity() {
        if(!read_ap()) return;
        cp_usb_bt_status bt; usb_bt_host_status(&bt);
        uint8_t mac[6]; if(esp_efuse_mac_get_default(mac)!=ESP_OK) { fail("chip_identity_unavailable"); return; }
        char serial[13]; snprintf(serial,sizeof(serial),"%02X%02X%02X%02X%02X%02X",mac[0],mac[1],mac[2],mac[3],mac[4],mac[5]);
        iap2::wireless::Identification identity;
        identity.product_name=iap2::wireless::literal(BSP_CARPLAY_NAME);
        identity.model=iap2::wireless::literal(BSP_BOARD_NAME);
        identity.manufacturer=iap2::wireless::literal("Sila CarPlay project");
        identity.serial={serial,12}; identity.firmware=iap2::wireless::literal("1.0");
        identity.hardware=iap2::wireless::literal("CoreP4X");
        memcpy(identity.bluetooth_address.bytes,bt.controller.address,6);
        identity.route_guidance=true;
        iap2::Body<> b;
        if(!iap2::wireless::build_identification(b,identity,access_point())) { fail("wireless_identity_invalid"); return; }
        if(send(0x1d01,b)) { identity_sent=true; ESP_LOGI(tag,"WIRELESS_IDENTIFICATION_SENT bytes=%u",unsigned(b.size())); }
    }
#endif
    iap2_core_t *core=nullptr;
    bool service_started=false;
    uint32_t epoch=0;
    bool availability_pending=false;
    bool stopped=false,identity_sent=false,identified=false,certificate_sent=false,signature_pending=false,signature_acked=false,authenticated=false;
    uint64_t deadline=0;
    iap2::AuthState auth;
    void fail(const char *reason,cp_event event=CP_IO_ERROR) {
        auth.reject(); ESP_LOGE(tag,"CONTROL_STOP reason=%s",reason); session_event(event); notify(Iap2ClientEvent::Failed); stopped=true;
    }
    bool send(uint16_t id,const uint8_t *body,size_t size,bool signature=false) {
        bool ok=iap2_core_send_csm_with_ack_callback(core,id,body,size,signature?acked:nullptr,signature?this:nullptr,now());
        if (!ok) fail("csm_send_failed");
        return ok;
    }
    template<size_t N> bool send(uint16_t id,const iap2::Body<N> &body,bool signature=false) {
        if (!body.ok()) { fail("body_capacity"); return false; }
        return send(id,body.data(),body.size(),signature);
    }
    static bool tx(const uint8_t *p,size_t n,void *ctx) {
        auto &c=*static_cast<Client *>(ctx); return c.transport.write(c.transport.context,p,n);
    }
    static void state(iap2_core_state_t state,const char *reason,void *ctx) {
        auto &c=*static_cast<Client *>(ctx);
        ESP_LOGI(tag,"LINK_STATE=%u reason=%s",unsigned(state),reason?reason:"");
        if (state==IAP2_CORE_NEGOTIATING) ESP_LOGI(tag,"IAP2_MARKER_OK; synchronizing link");
        if (state==IAP2_CORE_READY) { ESP_LOGI(tag,"IAP2_LINK_READY"); c.deadline=now()+30000; }
        if (state==IAP2_CORE_DEAD) c.stopped=true;
    }
    static void acked(uint16_t id,void *ctx) {
        auto &c=*static_cast<Client *>(ctx);
        if (id==0xaa03 && c.signature_pending) { if(!c.auth.signature_acknowledged()) { c.fail("invalid_signature_ack"); return; } c.signature_acked=true; ESP_LOGI(tag,"MFI_SIGNATURE_ACKED"); }
    }
    void identity() {
#if CONFIG_COREP4X_WIRELESS_CARPLAY
        if(wireless()) { wireless_identity(); return; }
#endif
        int ncm_interface=tab5_usb_ncm_interface();
        if(ncm_interface<0) ncm_interface=CONFIG_TAB5_IAP2_NCM_INTERFACE;
        if(ncm_interface<0) { fail("ncm_profile_not_configured",CP_PROFILE_MISSING); return; }
        iap2::Body<> b;
        uint8_t mac[6]; if(esp_efuse_mac_get_default(mac)!=ESP_OK) { fail("chip_identity_unavailable"); return; }
        char serial[13]; snprintf(serial,sizeof(serial),"%02X%02X%02X%02X%02X%02X",mac[0],mac[1],mac[2],mac[3],mac[4],mac[5]);
        b.text(0,BSP_CARPLAY_NAME); b.text(1,BSP_BOARD_NAME); b.text(2,"Sila CarPlay project"); b.text(3,serial); b.text(4,"1.0"); b.text(5,"Sila");
        // Wired control profile from the working DiPlay implementation. The phone
        // rejects parameters 6 and 7 when only authentication and power messages
        // are declared. Update messages are consumed below; no EA, location or
        // vehicle data is offered.
        constexpr uint16_t sent[]={0xaa01,0xaa03,0x5000,0x5002,0x5200,0x5203,0xae00,0xae02,0x4157,0x4159,0x4154,0x4156,0xae03,0x4301};
        constexpr uint16_t received[]={0xaa00,0xaa02,0xaa04,0xaa05,0x5001,0x5201,0x5202,0xae01,0x4158,0x4155,0x4300};
        b.list(6,sent,sizeof(sent)/sizeof(*sent)); b.list(7,received,sizeof(received)/sizeof(*received));
        b.u8(8,2); b.u16(9,20); b.text(12,"en"); b.text(13,"en");
        iap2::Body<128> usb;
        usb.u16(0,0); usb.text(1,"USBHostTransport"); usb.add(2,nullptr,0);
        usb.u8(3,ncm_interface); // Explicitly provisioned phone profile, not inferred from S3.
        usb.add(4,nullptr,0); b.group(16,usb);
        // Display component required by the route-guidance messages declared above.
        iap2::Body<96> route;
        route.u16(0,42); route.text(1,"RouteGuidance"); route.u16(2,64); route.u16(4,64); route.u16(6,8); b.group(30,route);
        if (send(0x1d01,b)) { identity_sent=true; ESP_LOGI(tag,"IDENTIFICATION_SENT bytes=%u usb_interface=%d",unsigned(b.size()),ncm_interface); }
    }
    void certificate() {
        // This wired iPhone requests authentication before StartIdentification.
        // Keep those two exchanges independent; never infer either one's success.
        if(!auth_port_is_configured()) { fail("authentication_identity_missing",CP_AUTH_MISSING); return; }
        uint8_t bytes[1536]; size_t length=sizeof(bytes);
        esp_err_t e=auth_port_read_certificate(bytes,&length);
        if (e!=ESP_OK || !length || length>sizeof(bytes)) { fail("authentication_identity_missing",CP_AUTH_MISSING); return; }
        iap2::Body<1540> b; b.add(0,bytes,length);
        if (send(0xaa01,b)) { if(!auth.certificate_sent()) { fail("duplicate_certificate_request"); return; } certificate_sent=true; ESP_LOGI(tag,"MFI_CERTIFICATE_SENT bytes=%u",unsigned(length)); }

    }
    void challenge(const uint8_t *body,size_t size) {
        iap2::Parameter p;
        if (!auth.can_sign() || !certificate_sent || signature_pending || !iap2::parameter_zero(body,size,p) || p.size!=32) { fail("invalid_authentication_challenge"); return; }
        uint8_t signature[64]; size_t length=sizeof(signature);
        esp_err_t e=auth_port_sign_challenge(p.data,p.size,signature,&length);
        if (e!=ESP_OK || length!=64) { mbedtls_platform_zeroize(signature,sizeof(signature)); fail("challenge_signing_failed"); return; }
        iap2::Body<68> b; b.add(0,signature,length);
        if(!auth.signature_sent()) { mbedtls_platform_zeroize(signature,sizeof(signature)); fail("invalid_signature_state"); return; }
        signature_pending=true;
        if (send(0xaa03,b,true)) ESP_LOGI(tag,"MFI_SIGNATURE_SENT digest_bytes=32 signature_bytes=64");
        mbedtls_platform_zeroize(signature,sizeof(signature));

    }
    void accepted() {
        if (!certificate_sent || !signature_pending || !signature_acked || authenticated || !auth.accept()) { fail("unexpected_authentication_success"); return; }
        authenticated=true; deadline=now()+30000;
        ESP_LOGI(tag,"IAP2_AUTHENTICATED phone accepted challenge response");
        if (identified) ready();
    }
    void ready() {
        session_event(CP_AUTH_OK);
        notify(Iap2ClientEvent::Authenticated);
        ESP_LOGI(tag,"IAP2_CONTROL_READY authentication and identification accepted");
        // Do not claim that the unknown board VBUS path can deliver a charging current.
        iap2::Body<16> power; power.u16(0,0); power.u8(1,0); send(0xae03,power);
        if(wireless()) {
            iap2::Body<64> now_playing,attributes,playlist;
            for(uint16_t id:{1,4,6,12,26}) attributes.add(id,nullptr,0);
            for(uint16_t id:{0,1,7}) playlist.add(id,nullptr,0);
            now_playing.group(0,attributes); now_playing.group(1,playlist); send(0x5000,now_playing);
            iap2::Body<16> route; route.u16(0,42); route.add(1,nullptr,0); route.add(2,nullptr,0); send(0x5200,route);
            iap2::Body<16> power_updates; for(uint16_t id:{4,5,6}) power_updates.add(id,nullptr,0); send(0xae00,power_updates);
            iap2::Body<16> communications; for(uint16_t id:{0,4,5}) communications.add(id,nullptr,0); send(0x4157,communications);
            iap2::Body<24> calls; for(uint16_t id:{0,1,2,3,4,11}) calls.add(id,nullptr,0); send(0x4154,calls);
            deadline=0;
            ESP_LOGI(tag,"Wireless control authenticated; waiting for phone Wi-Fi request");
        } else ESP_LOGI(tag,"Waiting for CarPlayAvailability before starting wired AirPlay");
    }
    void start_media() {
        if (!availability_pending || !identified || !authenticated) return;
#if CONFIG_COREP4X_WIRELESS_CARPLAY
        if(wireless()) {
            if(options->mode==Iap2ClientMode::AirPlay) { availability_pending=false; return; }
            if(!read_ap()) return;
            if(!tab5_airplay_port()) return;
            airplay_identity_config_t config={};
            if(airplay_identity_port_get_config(&config)!=ESP_OK) { fail("airplay_config_failed"); return; }
            char ip[16]; snprintf(ip,sizeof(ip),IPSTR,IP2STR(&ap.ipv4.ip));
            iap2::wireless::Text addresses[]={iap2::wireless::Text(ip,strlen(ip))};
            iap2::wireless::Receiver receiver;
            receiver.ip_addresses=addresses; receiver.ip_address_count=1; receiver.port=tab5_airplay_port();
            receiver.device_identifier={config.device_identifier,strlen(config.device_identifier)};
            receiver.public_key={config.public_key,strlen(config.public_key)};
            receiver.source_version={config.source_version,strlen(config.source_version)};
            iap2::Body<> body;
            if(!iap2::wireless::build_start_session(body,access_point(),receiver)) { fail("wireless_start_invalid"); return; }
            availability_pending=false;
            if(send(0x4301,body)) { deadline=0; notify(Iap2ClientEvent::StartSent); ESP_LOGI(tag,"WIRELESS_CARPLAY_START_SENT port=%u",receiver.port); }
            return;
        }
#endif
        char address[64];
        if (!ncm_host_ipv6(address,sizeof(address))) return;
        availability_pending=false;
        if(!service_started) {
            if(tab5_airplay_start(epoch)!=ESP_OK) { fail("airplay_listener_failed"); return; }
            service_started=true;
        }
        airplay_identity_config_t config={};
        if(airplay_identity_port_get_config(&config)!=ESP_OK) { fail("airplay_config_failed"); return; }
        session_event(CP_NETWORK_OK);
        iap2::Body<> body; iap2::Body<96> wired;
        wired.text(0,address); body.group(0,wired);
        body.u32(2,tab5_airplay_port());
        body.text(3,config.device_identifier); body.text(4,config.public_key); body.text(5,config.source_version);
        deadline=0;
        if (send(0x4301,body)) ESP_LOGI(tag,"CARPLAY_START_SESSION IPv6=%s port=%u",address,tab5_airplay_port());
    }
    static void message(uint16_t id,const uint8_t *body,size_t size,void *ctx) {
        auto &c=*static_cast<Client *>(ctx);
        if (c.stopped) return;
        ESP_LOGI(tag,"CSM_RX id=%04x bytes=%u",id,unsigned(size));
        switch (id) {
        case 0x1d00: c.identity(); break;
        case 0x1d02:
            if (!c.identity_sent) { c.fail("unsolicited_identification_success"); break; }
            c.identified=true; c.deadline=now()+30000;
            ESP_LOGI(tag,"IAP2_IDENTIFIED");
            if (c.authenticated) c.ready();
            break;
        case 0x1d03: {
            iap2::Parameters cursor(body,size); iap2::Parameter p;
            while (cursor.next(p)) ESP_LOGW(tag,"IDENTIFICATION_REJECTED parameter=%u bytes=%u",p.id,unsigned(p.size));
            c.fail(cursor.complete()?"identification_rejected":"malformed_identification_rejection"); break;
        }
        case 0xaa00: c.certificate(); break;
        case 0xaa02: c.challenge(body,size); break;
        case 0xaa04: c.fail("phone_rejected_authentication",CP_AUTH_REJECTED); break;
        case 0xaa05: c.accepted(); break;
        case 0x4300:
#if CONFIG_COREP4X_WIRELESS_CARPLAY
            if(c.wireless()) {
                iap2::wireless::Availability availability;
                if(!iap2::wireless::parse_availability(body,size,availability)) { c.fail("invalid_wireless_availability"); break; }
                c.availability_pending=availability.wireless.present && availability.wireless.has_available && availability.wireless.available;
                ESP_LOGI(tag,"WIRELESS_AVAILABILITY available=%u",c.availability_pending); break;
            }
#endif
            c.availability_pending=true; ESP_LOGI(tag,"CARPLAY_AVAILABILITY received"); break;
#if CONFIG_COREP4X_WIRELESS_CARPLAY
        case 0x5702:
            if(c.wireless()) c.credentials();
            break;
        case 0x4e0d: {
            bool available=false;
            if(!c.wireless() || !iap2::wireless::parse_wireless_update(body,size,available)) { c.fail("invalid_wireless_update"); break; }
            ESP_LOGI(tag,"WIRELESS_UPDATE available=%u",available); break;
        }
        case 0x4e0e: {
            iap2::wireless::TransportIdentifiers identifiers;
            if(!c.wireless() || !iap2::wireless::parse_transport_identifiers(body,size,identifiers)) { c.fail("invalid_transport_identifier"); break; }
            c.credentials(); break;
        }
#endif
        case 0x5001: case 0x5201: case 0x5202: case 0xae01: case 0x4158: case 0x4155:
            // Consume notifications without inventing measurements or app data.
            break;
        default: ESP_LOGW(tag,"Unhandled CSM id=%04x",id); break;
        }
    }
};
}

void iap2_client_run(const Iap2Transport &transport,uint32_t epoch,const Iap2ClientOptions *options) {
    Client c{transport,options}; c.epoch=epoch;
    c.core=iap2_core_create(Client::tx,Client::message,Client::state,&c);
    if (!c.core) { ESP_LOGE(tag,"Link allocation failed"); return; }
    if(c.wireless()) iap2_core_set_profile(c.core,options->mode==Iap2ClientMode::Bluetooth?IAP2_PROFILE_RFCOMM:IAP2_PROFILE_AIRPLAY);
    c.deadline=now()+30000;
    iap2_core_start(c.core,now());
    uint8_t bytes[2048];
    while (!c.stopped && (options && options->alive?options->alive(options->context):mux_transport_alive(epoch))) {
        int n=transport.read(transport.context,bytes,sizeof(bytes),50);
        if (n<0) { c.fail("service_closed"); break; }
        if (n) iap2_core_feed(c.core,bytes,size_t(n),now());
        iap2_core_advance_time(c.core,now());
        c.start_media();
        if (c.deadline && now()>c.deadline) c.fail("control_stage_timeout");
        vTaskDelay(1);
    }
    ESP_LOGI(tag,"CONTROL_END identified=%u authenticated=%u rx_messages=%lu bad_frames=%lu",c.identified,c.authenticated,
        (unsigned long)iap2_core_rx_frames(c.core),(unsigned long)iap2_core_bad_frames(c.core));
    iap2_core_destroy(c.core);
    if(c.service_started) tab5_airplay_stop();
}
