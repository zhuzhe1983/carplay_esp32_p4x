#pragma once
#include <stdbool.h>
#include <stdint.h>
#ifdef ESP_PLATFORM
#include "sdkconfig.h"
#endif
/* Stream connection IDs seen in one RTSP session. Each ID derives a stream key,
 * so an ID that was torn down must not be set up again. The default profile
 * keeps its existing 32-entry cache/oldest-retired eviction policy. CoreWireless
 * additionally retains an exact, non-evicting history for the entire RTSP /
 * Pair-Verify session. Its containing session must be allocated in PSRAM. */
#define AIRPLAY_MEDIA_KEYS_MAX 32u
#define AIRPLAY_MEDIA_KEYS_HISTORY_MAX 4096u
typedef struct { uint64_t id, type; bool active; } airplay_media_key_t;
typedef struct {
    airplay_media_key_t keys[AIRPLAY_MEDIA_KEYS_MAX];
    unsigned count;
#if defined(CONFIG_COREP4X_WIRELESS_CARPLAY) && CONFIG_COREP4X_WIRELESS_CARPLAY
    uint64_t used_ids[AIRPLAY_MEDIA_KEYS_HISTORY_MAX];
    unsigned history_count;
#endif
} airplay_media_keys_t;
typedef enum { AIRPLAY_MEDIA_KEY_NEW, AIRPLAY_MEDIA_KEY_ACTIVE, AIRPLAY_MEDIA_KEY_REJECTED } airplay_media_key_state_t;
/* NEW: unseen ID. ACTIVE: same live stream set up again. REJECTED: retired ID or type change. */
airplay_media_key_state_t airplay_media_keys_check(const airplay_media_keys_t *keys, uint64_t id, uint64_t type);
/* True if `extra` new IDs fit once retired cache entries are evicted. In
 * CoreWireless, the exact history must also have room. Retirement never frees
 * history capacity; exhaustion requires a new RTSP / Pair-Verify session. */
bool airplay_media_keys_have_room(const airplay_media_keys_t *keys, unsigned extra);
/* Records a started stream. A new screen stream (type >= 110) retires older keys of its type. */
bool airplay_media_keys_record(airplay_media_keys_t *keys, uint64_t id, uint64_t type);
/* Retire only the stream actually removed from a media slot. Audio streams of
 * the same type may coexist; do not replace this operation with retire_type. */
void airplay_media_keys_retire_id(airplay_media_keys_t *keys, uint64_t id);
void airplay_media_keys_retire_type(airplay_media_keys_t *keys, uint64_t type);
void airplay_media_keys_retire_all(airplay_media_keys_t *keys);
