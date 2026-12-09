#include "airplay_media_keys.h"
#include <string.h>

airplay_media_key_state_t airplay_media_keys_check(const airplay_media_keys_t *keys, uint64_t id, uint64_t type)
{
#if defined(CONFIG_COREP4X_WIRELESS_CARPLAY) && CONFIG_COREP4X_WIRELESS_CARPLAY
    if (keys == NULL || keys->count > AIRPLAY_MEDIA_KEYS_MAX ||
        keys->history_count > AIRPLAY_MEDIA_KEYS_HISTORY_MAX) return AIRPLAY_MEDIA_KEY_REJECTED;
#endif
    for (unsigned k = 0; k < keys->count; ++k) {
        if (keys->keys[k].id != id) continue;
        return keys->keys[k].active && keys->keys[k].type == type ? AIRPLAY_MEDIA_KEY_ACTIVE : AIRPLAY_MEDIA_KEY_REJECTED;
    }
#if defined(CONFIG_COREP4X_WIRELESS_CARPLAY) && CONFIG_COREP4X_WIRELESS_CARPLAY
    /* Cache eviction must never make an old key/nonce domain appear new. */
    for (unsigned k = 0; k < keys->history_count; ++k)
        if (keys->used_ids[k] == id) return AIRPLAY_MEDIA_KEY_REJECTED;
#endif
    return AIRPLAY_MEDIA_KEY_NEW;
}

bool airplay_media_keys_have_room(const airplay_media_keys_t *keys, unsigned extra)
{
#if defined(CONFIG_COREP4X_WIRELESS_CARPLAY) && CONFIG_COREP4X_WIRELESS_CARPLAY
    if (keys == NULL || keys->count > AIRPLAY_MEDIA_KEYS_MAX ||
        keys->history_count > AIRPLAY_MEDIA_KEYS_HISTORY_MAX) return false;
#endif
    unsigned active = 0;
    for (unsigned k = 0; k < keys->count; ++k) active += keys->keys[k].active;
#if defined(CONFIG_COREP4X_WIRELESS_CARPLAY) && CONFIG_COREP4X_WIRELESS_CARPLAY
    return extra <= AIRPLAY_MEDIA_KEYS_MAX - active &&
           extra <= AIRPLAY_MEDIA_KEYS_HISTORY_MAX - keys->history_count;
#else
    return active + extra <= AIRPLAY_MEDIA_KEYS_MAX;
#endif
}

static bool evict_oldest_retired(airplay_media_keys_t *keys)
{
    for (unsigned k = 0; k < keys->count; ++k) {
        if (keys->keys[k].active) continue;
        memmove(&keys->keys[k], &keys->keys[k + 1], (keys->count - k - 1) * sizeof(keys->keys[0]));
        --keys->count;
        return true;
    }
    return false;
}

bool airplay_media_keys_record(airplay_media_keys_t *keys, uint64_t id, uint64_t type)
{
#if defined(CONFIG_COREP4X_WIRELESS_CARPLAY) && CONFIG_COREP4X_WIRELESS_CARPLAY
    const airplay_media_key_state_t state = airplay_media_keys_check(keys,id,type);
    if (state == AIRPLAY_MEDIA_KEY_ACTIVE) return true;
    if (state == AIRPLAY_MEDIA_KEY_REJECTED ||
        keys->history_count == AIRPLAY_MEDIA_KEYS_HISTORY_MAX) return false;
    /* Check history capacity before any screen retirement/cache eviction, so
     * a rejected admission cannot change the active stream or forget an ID. */
    for (unsigned k = 0; k < keys->count; ++k)
        if (type >= 110 && keys->keys[k].type == type) keys->keys[k].active = false;
#else
    bool known = false;
    for (unsigned k = 0; k < keys->count; ++k) {
        if (keys->keys[k].id == id) known = true;
        else if (type >= 110 && keys->keys[k].type == type) keys->keys[k].active = false;
    }
    if (known) return true;
#endif
    if (keys->count == AIRPLAY_MEDIA_KEYS_MAX && !evict_oldest_retired(keys)) return false;
    keys->keys[keys->count++] = (airplay_media_key_t){ .id = id, .type = type, .active = true };
#if defined(CONFIG_COREP4X_WIRELESS_CARPLAY) && CONFIG_COREP4X_WIRELESS_CARPLAY
    keys->used_ids[keys->history_count++] = id;
#endif
    return true;
}

void airplay_media_keys_retire_id(airplay_media_keys_t *keys, uint64_t id)
{
    if (keys == NULL) return;
    for (unsigned k = 0; k < keys->count; ++k)
        if (keys->keys[k].id == id) keys->keys[k].active = false;
}

void airplay_media_keys_retire_type(airplay_media_keys_t *keys, uint64_t type)
{
    for (unsigned k = 0; k < keys->count; ++k) if (keys->keys[k].type == type) keys->keys[k].active = false;
}

void airplay_media_keys_retire_all(airplay_media_keys_t *keys)
{
    for (unsigned k = 0; k < keys->count; ++k) keys->keys[k].active = false;
}
