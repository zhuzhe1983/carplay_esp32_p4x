/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define AIRPLAY_IAP_EVENT_MAX_DATA_BYTES 2048U
#define AIRPLAY_IAP_EVENT_MAX_PLIST_BYTES (AIRPLAY_IAP_EVENT_MAX_DATA_BYTES + 98U)
#define AIRPLAY_IAP_EVENT_MAX_PLAINTEXT (AIRPLAY_IAP_EVENT_MAX_PLIST_BYTES + 192U)

/* Encode {type:"iAPSendMessage", params:{data:<binary data>}}. No transport or
 * authentication side effects. On failure output_len is zero. Output and data
 * must not overlap; data must contain a complete caller-owned iAP2 byte slice. */
bool airplay_iap_event_plist_encode(const uint8_t *data,size_t size,
    uint8_t *output,size_t capacity,size_t *output_len);

/* One plaintext event POST /command. A nonzero event stream ID is preserved in
 * X-Apple-StreamID; cseq must be nonzero and allocated under the session lock. */
bool airplay_iap_event_build_command(uint32_t stream_id,uint32_t cseq,
    const uint8_t *data,size_t size,uint8_t *output,size_t capacity,size_t *output_len);

#ifdef __cplusplus
}
#endif
