// SPDX-License-Identifier: GPL-3.0-or-later
// Wireless bootstrap reference: PlayPort 9a0882dd0ffe48e467b59d58b12d81391df55ade.
#include "corep4x_wireless.h"
#include "corep4x_bt.h"
#include "corep4x_network.h"
#include "iap2_client.h"
#include "mux_channels.h"
#include "app_ui.h"
#include <atomic>
#include <cstring>
#include <new>
#include <cstdio>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
extern "C" {
#include "usb_bt_host.h"
#include "airplay_service.h"
#include "airplay_software_provider.h"
#include "airplay_identity_port.h"
#include "airplay_iap2_stream.h"
#include "airplay_rtsp_server.h"
#include "airplay_control_port.h"
#include "net_port.h"
#include "net_port_address.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "mbedtls/platform_util.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
}
namespace {
constexpr char tag[]="WIRELESS";
static portMUX_TYPE lock=portMUX_INITIALIZER_UNLOCKED;
static corep4x_wireless_status view;
static TaskHandle_t manager_task;
static std::atomic<bool> cancel{false},bt_running{false},wifi_running{false};
static std::atomic<bool> bluetooth_authenticated{false},tunnel_authenticated{false},media_ready{false};
static uint32_t session_epoch=0x80000000;
static std::atomic<uint32_t> wifi_control_exit{0};
struct Worker { uint32_t generation,event_epoch; bool wifi; };
static bool stream_alive(void *context) {
    auto &w=*static_cast<Worker *>(context);
    if(cancel.load()) return false;
    if(w.wifi) return airplay_iap2_stream_alive(w.generation);
    corep4x_bt_status bt; corep4x_bt_get_status(&bt);
    return bt.connected && bt.generation==w.generation;
}
static bool stream_write(void *context,const uint8_t *p,size_t n) {
    auto &w=*static_cast<Worker *>(context);
    if(!stream_alive(context)) return false;
    if(w.wifi) return airplay_control_port_send_iap_for_epoch(w.event_epoch,p,n);
    return corep4x_bt_write(p,n);
}
static int stream_read(void *context,uint8_t *p,size_t n,unsigned timeout) {
    auto &w=*static_cast<Worker *>(context);
    if(!stream_alive(context)) return -1;
    return w.wifi?airplay_iap2_stream_read(w.generation,p,n,timeout):corep4x_bt_read(p,n,timeout);
}
static void control_event(void *context,Iap2ClientEvent event) {
    const auto &w=*static_cast<Worker *>(context);
    if(!stream_alive(context)) return;
    if(event==Iap2ClientEvent::Authenticated) {
        if(w.wifi) tunnel_authenticated.store(true); else bluetooth_authenticated.store(true);
    }
    portENTER_CRITICAL(&lock);
    if(event==Iap2ClientEvent::CredentialsSent) view.credentials_sent=true;
    if(event==Iap2ClientEvent::StartSent) view.start_sent=true;
    if(event==Iap2ClientEvent::Failed) view.error=ESP_FAIL;
    portEXIT_CRITICAL(&lock);
}
static void control_worker(void *context) {
    auto *w=static_cast<Worker *>(context);
    const Iap2Transport transport={w,stream_write,stream_read};
    Iap2ClientOptions options;
    options.mode=w->wifi?Iap2ClientMode::AirPlay:Iap2ClientMode::Bluetooth;
    options.context=w; options.alive=stream_alive; options.event=control_event;
    iap2_client_run(transport,w->generation,&options);
    const bool wifi=w->wifi;
    if(wifi) {
        tunnel_authenticated.store(false);
        if(!cancel.load()) wifi_control_exit.store(w->generation);
        wifi_running.store(false);
    } else { corep4x_bt_disconnect(); bt_running.store(false); }
    delete w; vTaskDelete(nullptr);
}
static bool launch_worker(bool wifi,uint32_t generation) {
    auto *w=new(std::nothrow) Worker{generation,wifi?airplay_control_port_hid_epoch():0,wifi};
    if(!w) return false;
    (wifi?wifi_running:bt_running).store(true);
    if(xTaskCreate(control_worker,wifi?"iap2_wifi":"iap2_bt",12288,w,5,nullptr)!=pdPASS) {
        delete w; (wifi?wifi_running:bt_running).store(false); return false;
    }
    return true;
}
static bool register_receiver() {
    airplay_identity_config_t config={};
    if(airplay_identity_port_get_config(&config)!=ESP_OK || config.mdns_txt_record_count>16) return false;
    corep4x_network_bonjour_txt txt[16];
    for(size_t i=0;i<config.mdns_txt_record_count;++i) txt[i]={config.mdns_txt_records[i].key,config.mdns_txt_records[i].value};
    return corep4x_network_register_airplay(config.mdns_instance_name,tab5_airplay_port(),txt,config.mdns_txt_record_count)==ESP_OK;
}
static void request_phone_connect(const corep4x_network_carplay_control *phone,void *context) {
    bool *sent=static_cast<bool *>(context); if(*sent || !phone || cancel.load()) return;
    airplay_identity_config_t identity={};
    if(airplay_identity_port_get_config(&identity)!=ESP_OK) return;
    int fd=socket(phone->address.ss_family,SOCK_STREAM,IPPROTO_TCP); if(fd<0) return;
    timeval timeout={.tv_sec=1,.tv_usec=0};
    setsockopt(fd,SOL_SOCKET,SO_RCVTIMEO,&timeout,sizeof(timeout));
    setsockopt(fd,SOL_SOCKET,SO_SNDTIMEO,&timeout,sizeof(timeout));
    int flags=fcntl(fd,F_GETFL,0);
    if(flags<0 || fcntl(fd,F_SETFL,flags|O_NONBLOCK)<0) { close(fd); return; }
    int connected=connect(fd,reinterpret_cast<const sockaddr *>(&phone->address),phone->address_length);
    if(connected<0 && errno==EINPROGRESS) {
        fd_set writable; FD_ZERO(&writable); FD_SET(fd,&writable); timeval wait={.tv_sec=1,.tv_usec=0};
        if(select(fd+1,NULL,&writable,NULL,&wait)>0) {
            int error=0; socklen_t length=sizeof(error);
            if(getsockopt(fd,SOL_SOCKET,SO_ERROR,&error,&length)==0 && !error) connected=0;
        }
    }
    fcntl(fd,F_SETFL,flags);
    if(connected==0) {
        char request[256];
        const int size=snprintf(request,sizeof(request),"GET /ctrl-int/1/connect HTTP/1.1\r\nAirPlay-Receiver-Device-ID: %s\r\nConnection: close\r\n\r\n",identity.device_identifier);
        if(size>0 && size<int(sizeof(request)) && send(fd,request,size,0)==size) {
            char response[96]={}; const int n=recv(fd,response,sizeof(response)-1,0);
            if(n>0) { *sent=true; ESP_LOGI(tag,"Phone control connection request replied"); }
        }
    }
    close(fd);
}
static void stop_session() {
    cancel.store(true); corep4x_bt_set_service_enabled(false);
    airplay_iap2_stream_stop();
    /* Cooperative worker reads time out at 50 ms; never free task-owned state. */
    while(bt_running.load() || wifi_running.load()) vTaskDelay(pdMS_TO_TICKS(20));
    corep4x_network_unregister_airplay();
    tab5_airplay_stop_owned(session_epoch);
    net_port_select_network(NET_PORT_NETWORK_NCM,nullptr);
    corep4x_network_reserve_radio(false);
    corep4x_bt_set_radio_suspended(false);
    bluetooth_authenticated.store(false); tunnel_authenticated.store(false); media_ready.store(false); wifi_control_exit.store(0);
    portENTER_CRITICAL(&lock); view={}; portEXIT_CRITICAL(&lock);
}
static void manager(void *) {
    bool listening=false,bt_quiet=false; uint32_t bt_attempt=0,wifi_attempt=0;
    int64_t last_discovery=0; unsigned discovery_attempts=0;
    for(;;) {
        const bool wired=mux_transport_alive(mux_transport_generation());
        cp_usb_bt_status controller; usb_bt_host_status(&controller);
        corep4x_bt_status bt; corep4x_bt_get_status(&bt);
        const bool controller_present=controller.state==CP_USB_BT_CHECKED;
        if(listening && (wired || !controller_present)) {
            stop_session(); listening=false; bt_quiet=false; bt_attempt=wifi_attempt=0;
        }
        if(!listening && !wired && controller_present && bt.host_ready) {
            corep4x_network_reserve_radio(true);
            corep4x_network_status network; corep4x_network_get_status(&network);
            corep4x_network_ap_info ap={};
            if(network.paused && !network.connected && !network.connecting &&
               corep4x_network_get_ap_info(&ap)==ESP_OK && ap.ready) {
                cancel.store(false);
                if(++session_epoch==0) session_epoch=0x80000001;
                esp_err_t rc=tab5_airplay_set_bluetooth_address(controller.controller.address);
                if(rc==ESP_OK) rc=net_port_select_network(NET_PORT_NETWORK_WIFI_AP,ap.netif);
                if(rc==ESP_OK) rc=tab5_airplay_start_wireless(session_epoch);
                if(rc==ESP_OK && !register_receiver()) rc=ESP_FAIL;
                mbedtls_platform_zeroize(&ap,sizeof(ap));
                if(rc==ESP_OK) {
                    listening=true; bt_quiet=false; discovery_attempts=0; bt_attempt=wifi_attempt=0;
                    corep4x_bt_set_service_enabled(true);
                    portENTER_CRITICAL(&lock); view.listening=true; view.generation=session_epoch; view.error=ESP_OK; portEXIT_CRITICAL(&lock);
                    ESP_LOGI(tag,"Wi-Fi receiver listening port=%u; Bluetooth discovery enabled; Apple AP IE unsupported by installed hosted RPC",tab5_airplay_port());
                } else {
                    ESP_LOGW(tag,"Wireless listener startup failed: %s",esp_err_to_name(rc));
                    stop_session();
                    vTaskDelay(pdMS_TO_TICKS(1000));
                }
            }
        }
        if(listening) {
            corep4x_bt_get_status(&bt);
            if(bt.connected && bt.generation!=bt_attempt && !bt_running.load() && !bt_quiet) {
                bt_attempt=bt.generation;
                bluetooth_authenticated.store(false);
                if(!launch_worker(false,bt_attempt)) { corep4x_bt_disconnect(); portENTER_CRITICAL(&lock); view.error=ESP_ERR_NO_MEM; portEXIT_CRITICAL(&lock); }
            }
            uint32_t tunnel=airplay_iap2_stream_generation();
            bool tunnel_connected=airplay_iap2_stream_connected(tunnel);
            if(tunnel_connected && airplay_control_port_hid_epoch() && tunnel!=wifi_attempt && !wifi_running.load()) {
                wifi_attempt=tunnel; tunnel_authenticated.store(false);
                if(!launch_worker(true,tunnel)) { airplay_iap2_stream_stop(); portENTER_CRITICAL(&lock); view.error=ESP_ERR_NO_MEM; portEXIT_CRITICAL(&lock); }
            }
            if(wifi_attempt && !wifi_running.load() && wifi_control_exit.load()==wifi_attempt) {
                ESP_LOGW(tag,"Wi-Fi control ended; resetting owned session for reconnect");
                stop_session(); listening=false; bt_quiet=false; bt_attempt=wifi_attempt=0;
                continue;
            }
            if(tunnel_authenticated.load() && !bt_quiet) {
                /* C6 uses 2.4 GHz: stop Bluetooth connection/scanning once the
                 * authenticated Wi-Fi iAP2 stream owns control. */
                bt_quiet=true; corep4x_bt_set_radio_suspended(true);
                ESP_LOGI(tag,"Authenticated Wi-Fi control ready; Bluetooth host suspended for radio coexistence and media SRAM");
            }
            if(bt_quiet && wifi_attempt && !airplay_iap2_stream_alive(wifi_attempt) && !wifi_running.load()) {
                stop_session(); listening=false; bt_quiet=false;
            }
            if(bluetooth_authenticated.load() && !tunnel_connected && discovery_attempts<3 && esp_timer_get_time()-last_discovery>5000000) {
                bool sent=false; last_discovery=esp_timer_get_time(); ++discovery_attempts;
                corep4x_network_query_carplay_control(500,2,request_phone_connect,&sent);
            }
            portENTER_CRITICAL(&lock);
            view.bluetooth_authenticated=bluetooth_authenticated.load(); view.tunnel_connected=tunnel_connected;
            view.tunnel_authenticated=tunnel_authenticated.load(); view.media_active=media_ready.load();
            portEXIT_CRITICAL(&lock);
        }
        vTaskDelay(pdMS_TO_TICKS(100));
    }
}
}
extern "C" esp_err_t corep4x_wireless_init(void) {
    if(manager_task) return ESP_OK;
    esp_err_t rc=airplay_iap2_stream_init(); if(rc!=ESP_OK) return rc;
    return xTaskCreate(manager,"wireless_owner",8192,nullptr,5,&manager_task)==pdPASS?ESP_OK:ESP_ERR_NO_MEM;
}
extern "C" void corep4x_wireless_get_status(corep4x_wireless_status *out) {
    if(!out) return;
    portENTER_CRITICAL(&lock); *out=view; portEXIT_CRITICAL(&lock);
}
extern "C" void corep4x_wireless_media_ready(void) {
    if(!media_ready.exchange(true)) { ESP_LOGI(tag,"Wireless video frame displayed"); tab5_ui_status(CP_STREAMING,CP_ERR_NONE); }
}
