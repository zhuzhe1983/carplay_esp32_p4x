// SPDX-License-Identifier: GPL-3.0-or-later
// SDP field layout follows LIVI sdp.rs (6f08c8c82634d3ec661b164df91d191c984267bf).
// Original implementation here uses ESP-IDF database APIs, not copied Rust code.
#include "corep4x_bt_sdp.h"
#include "esp_idf_version.h"
#include "freertos/FreeRTOS.h"
#include "common/bt_target.h"
#include "stack/btu.h"
#include "stack/sdp_api.h"
#include "stack/sdpdefs.h"
#include "bta/bta_sys.h"
#include "osi/thread.h"
#include <string.h>

#if ESP_IDF_VERSION != ESP_IDF_VERSION_VAL(5, 5, 3)
#error "Review the private Bluedroid SDP integration before changing ESP-IDF"
#endif

/* Canonical/network byte order. The phone's ...decacafe query UUID is distinct. */
static const uint8_t accessory_uuid[16] = {
    0,0,0,0, 0xde,0xca,0xfa,0xde, 0xde,0xca,0xde,0xaf,0xde,0xca,0xca,0xff
};
static const uint8_t carplay_uuid[16] = {
    0xec,0x88,0x43,0x48, 0xcd,0x41,0x40,0xa2, 0x97,0x27,0x57,0x5d,0x50,0xbf,0x1f,0xd3
};
static portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;
static corep4x_bt_sdp_status status;
static uint32_t handles[2]; /* Only the BTU worker mutates live record handles. */
static bool request_publish;
static uint8_t requested_scn[2];

static uint32_t create_record(const uint8_t uuid[16], uint8_t scn, const char *name)
{
    if (!scn || scn > 30 || !name) return 0;
    const size_t name_len = strlen(name);
    if (name_len > 31) return 0;
    /* The UUID descriptor + all sixteen bytes require SEVENTEEN bytes. */
    uint8_t service[17] = {0x1c};
    memcpy(service + 1, uuid, 16);
    uint8_t record_state[4] = {0};
    uint8_t availability = 0xff;
    char text[32] = {0};
    memcpy(text, name, name_len);
    uint16_t browse = UUID_SERVCLASS_PUBLIC_BROWSE_GROUP;
    tSDP_PROTOCOL_ELEM protocols[2] = {0};
    protocols[0].protocol_uuid = UUID_PROTOCOL_L2CAP;
    protocols[1].protocol_uuid = UUID_PROTOCOL_RFCOMM;
    protocols[1].num_params = 1;
    protocols[1].params[0] = scn;
    uint32_t handle = SDP_CreateRecord();
    if (!handle) return 0;
    /* Total user value bytes are < 96, well below the pinned SDK's 300-byte
     * default attribute pad. Text is writable, though truncation is not needed. */
    bool ok = SDP_AddAttribute(handle, ATTR_ID_SERVICE_CLASS_ID_LIST,
                              DATA_ELE_SEQ_DESC_TYPE, sizeof(service), service);
    ok = ok && SDP_AddAttribute(handle, ATTR_ID_SERVICE_RECORD_STATE,
                               UINT_DESC_TYPE, sizeof(record_state), record_state);
    ok = ok && SDP_AddProtocolList(handle, 2, protocols);
    ok = ok && SDP_AddUuidSequence(handle, ATTR_ID_BROWSE_GROUP_LIST, 1, &browse);
    ok = ok && SDP_AddAttribute(handle, ATTR_ID_SERVICE_AVAILABILITY,
                               UINT_DESC_TYPE, 1, &availability);
    ok = ok && SDP_AddProfileDescriptorList(handle, UUID_SERVCLASS_SERIAL_PORT, 0x0100);
    ok = ok && SDP_AddAttribute(handle, ATTR_ID_SERVICE_NAME,
                               TEXT_STR_DESC_TYPE, name_len, (uint8_t *)text);
    if (!ok) { SDP_DeleteRecord(handle); return 0; }
    return handle;
}

static void build_on_btu(void *unused)
{
    (void)unused;
    bool publish;
    uint8_t scn[2];
    portENTER_CRITICAL(&lock);
    publish = request_publish;
    memcpy(scn, requested_scn, sizeof(scn));
    portEXIT_CRITICAL(&lock);
    esp_err_t rc = ESP_OK;
    if (publish && !handles[0] && !handles[1]) {
        handles[0] = create_record(accessory_uuid, scn[0], "Wireless iAP");
        if (handles[0]) handles[1] = create_record(carplay_uuid, scn[1], "CarPlay");
        if (!handles[0] || !handles[1]) {
            if (handles[0]) SDP_DeleteRecord(handles[0]);
            if (handles[1]) SDP_DeleteRecord(handles[1]);
            handles[0] = handles[1] = 0;
            rc = ESP_FAIL;
        } else {
            bta_sys_add_uuid_128((uint8_t *)accessory_uuid);
            bta_sys_add_uuid_128((uint8_t *)carplay_uuid);
        }
    } else if (!publish) {
        if (handles[0]) {
            bta_sys_remove_uuid_128((uint8_t *)accessory_uuid);
            if (!SDP_DeleteRecord(handles[0])) rc = ESP_FAIL;
        }
        if (handles[1]) {
            bta_sys_remove_uuid_128((uint8_t *)carplay_uuid);
            if (!SDP_DeleteRecord(handles[1])) rc = ESP_FAIL;
        }
        handles[0] = handles[1] = 0;
    }
    portENTER_CRITICAL(&lock);
    status.ready = handles[0] && handles[1];
    status.error = rc;
    status.pending = false;
    portEXIT_CRITICAL(&lock);
}

esp_err_t corep4x_bt_sdp_request(bool publish, uint8_t iap_scn, uint8_t cp_scn)
{
    if (publish && (!iap_scn || iap_scn > 30 || !cp_scn || cp_scn > 30 || iap_scn == cp_scn))
        return ESP_ERR_INVALID_ARG;
    osi_thread_t *thread = btu_get_current_thread();
    if (!thread) return ESP_ERR_INVALID_STATE;
    portENTER_CRITICAL(&lock);
    if (status.pending) { portEXIT_CRITICAL(&lock); return ESP_ERR_INVALID_STATE; }
    status.pending = true;
    request_publish = publish;
    requested_scn[0] = iap_scn;
    requested_scn[1] = cp_scn;
    portEXIT_CRITICAL(&lock);
    if (!osi_thread_post(thread, build_on_btu, NULL, 0, 0)) {
        portENTER_CRITICAL(&lock);
        status.pending = false;
        status.error = ESP_ERR_NO_MEM;
        portEXIT_CRITICAL(&lock);
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

void corep4x_bt_sdp_get_status(corep4x_bt_sdp_status *out)
{
    if (!out) return;
    portENTER_CRITICAL(&lock); *out = status; portEXIT_CRITICAL(&lock);
}

void corep4x_bt_sdp_host_reset(void)
{
    /* The manager calls this only after deinit, not to cancel an in-flight job. */
    portENTER_CRITICAL(&lock);
    memset(&status, 0, sizeof(status));
    handles[0] = handles[1] = 0;
    portEXIT_CRITICAL(&lock);
}
