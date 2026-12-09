#include <assert.h>
#include <stdio.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include "airplay_media_keys.h"

#if defined(CONFIG_COREP4X_WIRELESS_CARPLAY) && CONFIG_COREP4X_WIRELESS_CARPLAY
static void exact_id_retirement(uint64_t type)
{
    airplay_media_keys_t *keys=calloc(1,sizeof(*keys));
    assert(keys);
    const uint64_t a=UINT64_C(0xa000000000000001),b=UINT64_C(0xb000000000000001);
    assert(airplay_media_keys_record(keys,a,type));
    const unsigned used=keys->history_count;
    assert(airplay_media_keys_record(keys,a,type));
    assert(keys->history_count==used); // Active repeats never consume history.
    assert(!airplay_media_keys_record(keys,a,type+1));
    assert(airplay_media_keys_check(keys,a,type)==AIRPLAY_MEDIA_KEY_ACTIVE);
    airplay_media_keys_retire_id(keys,a); // Root reconciles the actual removed slot.
    airplay_media_keys_retire_id(keys,a); // Idempotent retirement.
    assert(airplay_media_keys_record(keys,b,type));
    assert(airplay_media_keys_check(keys,a,type)==AIRPLAY_MEDIA_KEY_REJECTED);
    assert(!airplay_media_keys_record(keys,a,type));
    assert(airplay_media_keys_check(keys,b,type)==AIRPLAY_MEDIA_KEY_ACTIVE);
    assert(keys->history_count==used+1);
    free(keys);
}

static void same_type_audio_coexists(void)
{
    airplay_media_keys_t *keys=calloc(1,sizeof(*keys));
    assert(keys);
    assert(airplay_media_keys_record(keys,10,100));
    assert(airplay_media_keys_record(keys,11,100));
    assert(airplay_media_keys_record(keys,12,100));
    assert(airplay_media_keys_check(keys,10,100)==AIRPLAY_MEDIA_KEY_ACTIVE);
    assert(airplay_media_keys_check(keys,11,100)==AIRPLAY_MEDIA_KEY_ACTIVE);
    assert(airplay_media_keys_check(keys,12,100)==AIRPLAY_MEDIA_KEY_ACTIVE);
    airplay_media_keys_retire_id(keys,11);
    assert(airplay_media_keys_check(keys,10,100)==AIRPLAY_MEDIA_KEY_ACTIVE);
    assert(airplay_media_keys_check(keys,11,100)==AIRPLAY_MEDIA_KEY_REJECTED);
    assert(airplay_media_keys_check(keys,12,100)==AIRPLAY_MEDIA_KEY_ACTIVE);
    assert(!airplay_media_keys_record(keys,11,100));
    const unsigned used=keys->history_count;
    airplay_media_keys_retire_id(keys,999);
    assert(keys->history_count==used);
    free(keys);
}

static void screen_replaces_at_active_capacity(void)
{
    airplay_media_keys_t *keys=calloc(1,sizeof(*keys));
    assert(keys);
    for (uint64_t id=1;id<AIRPLAY_MEDIA_KEYS_MAX;++id)
        assert(airplay_media_keys_record(keys,id,100));
    assert(airplay_media_keys_record(keys,1000,110));
    assert(!airplay_media_keys_have_room(keys,1));
    // record() retains its original same-type screen replacement semantics.
    assert(airplay_media_keys_record(keys,1001,110));
    assert(keys->count==AIRPLAY_MEDIA_KEYS_MAX && keys->history_count==AIRPLAY_MEDIA_KEYS_MAX+1);
    assert(airplay_media_keys_check(keys,1000,110)==AIRPLAY_MEDIA_KEY_REJECTED);
    assert(airplay_media_keys_check(keys,1001,110)==AIRPLAY_MEDIA_KEY_ACTIVE);
    for (uint64_t id=1;id<AIRPLAY_MEDIA_KEYS_MAX;++id)
        assert(airplay_media_keys_check(keys,id,100)==AIRPLAY_MEDIA_KEY_ACTIVE);
    free(keys);
}

static void exact_history_capacity(void)
{
    airplay_media_keys_t *keys=calloc(1,sizeof(*keys)),*snapshot=malloc(sizeof(*snapshot));
    assert(keys && snapshot);
    const uint64_t base=UINT64_C(0x1234567800000000);
    for (unsigned n=0;n<AIRPLAY_MEDIA_KEYS_HISTORY_MAX;++n) {
        uint64_t id=base+n;
        assert(airplay_media_keys_check(keys,id,110)==AIRPLAY_MEDIA_KEY_NEW);
        assert(airplay_media_keys_have_room(keys,1));
        // Screen replacement leaves one active key, while the cache rolls over.
        assert(airplay_media_keys_record(keys,id,110));
        assert(keys->history_count==n+1);
        if (n==AIRPLAY_MEDIA_KEYS_HISTORY_MAX-2)
            assert(!airplay_media_keys_have_room(keys,2));
    }
    assert(keys->count==AIRPLAY_MEDIA_KEYS_MAX);
    assert(keys->history_count==AIRPLAY_MEDIA_KEYS_HISTORY_MAX);
    assert(airplay_media_keys_have_room(keys,0));
    assert(!airplay_media_keys_have_room(keys,1));
    assert(!airplay_media_keys_have_room(keys,UINT_MAX));
    // No probabilistic collision test: every inserted uint64 ID is checked.
    for (unsigned n=0;n<AIRPLAY_MEDIA_KEYS_HISTORY_MAX-1;++n) {
        assert(keys->used_ids[n]==base+n);
        assert(airplay_media_keys_check(keys,base+n,110)==AIRPLAY_MEDIA_KEY_REJECTED);
    }
    const uint64_t active=base+AIRPLAY_MEDIA_KEYS_HISTORY_MAX-1;
    assert(airplay_media_keys_check(keys,active,110)==AIRPLAY_MEDIA_KEY_ACTIVE);
    memcpy(snapshot,keys,sizeof(*keys));
    assert(airplay_media_keys_record(keys,active,110));
    assert(!memcmp(snapshot,keys,sizeof(*keys)));
    assert(!airplay_media_keys_record(keys,active,111));
    assert(!memcmp(snapshot,keys,sizeof(*keys)));
    // New ID admission fails without retiring the active screen or evicting cache.
    const uint64_t fresh=base+AIRPLAY_MEDIA_KEYS_HISTORY_MAX;
    assert(airplay_media_keys_check(keys,fresh,110)==AIRPLAY_MEDIA_KEY_NEW);
    assert(!airplay_media_keys_record(keys,fresh,110));
    assert(!memcmp(snapshot,keys,sizeof(*keys)));
    assert(!airplay_media_keys_record(keys,base,110));
    assert(!memcmp(snapshot,keys,sizeof(*keys)));
    airplay_media_keys_retire_all(keys);
    assert(keys->history_count==AIRPLAY_MEDIA_KEYS_HISTORY_MAX);
    assert(!airplay_media_keys_have_room(keys,1));
    assert(!airplay_media_keys_record(keys,fresh,100));
    assert(airplay_media_keys_check(keys,active,110)==AIRPLAY_MEDIA_KEY_REJECTED);
    assert(!airplay_media_keys_record(keys,active,110));
    // Only a fresh session (not retire_all) resets the key history.
    memset(keys,0,sizeof(*keys));
    assert(airplay_media_keys_record(keys,base,110));
    assert(keys->history_count==1);
    free(snapshot); free(keys);
}

static void full_width_ids(void)
{
    airplay_media_keys_t *keys=calloc(1,sizeof(*keys));
    assert(keys);
    const uint64_t ids[]={0,UINT64_C(1)<<32,UINT64_MAX};
    for (unsigned n=0;n<sizeof(ids)/sizeof(*ids);++n) {
        assert(airplay_media_keys_check(keys,ids[n],100)==AIRPLAY_MEDIA_KEY_NEW);
        assert(airplay_media_keys_record(keys,ids[n],100));
        assert(keys->used_ids[n]==ids[n]);
    }
    airplay_media_keys_retire_all(keys);
    for (unsigned n=0;n<sizeof(ids)/sizeof(*ids);++n) {
        assert(airplay_media_keys_check(keys,ids[n],100)==AIRPLAY_MEDIA_KEY_REJECTED);
        assert(!airplay_media_keys_record(keys,ids[n],100));
    }
    // A different full-width value sharing low bits remains genuinely unseen.
    assert(airplay_media_keys_check(keys,UINT64_C(2)<<32,100)==AIRPLAY_MEDIA_KEY_NEW);
    assert(airplay_media_keys_record(keys,UINT64_C(2)<<32,100));
    free(keys);
}
#endif

int main(void)
{
    airplay_media_keys_t keys = {0};
    /* A session: main audio, screen, then many navigation prompts. */
    assert(airplay_media_keys_record(&keys, 1, 100));
    assert(airplay_media_keys_record(&keys, 2, 110));
    for (uint64_t prompt = 0; prompt < 200; ++prompt) {
        const uint64_t id = 1000 + prompt;
        assert(airplay_media_keys_check(&keys, id, 101) == AIRPLAY_MEDIA_KEY_NEW);
        assert(airplay_media_keys_have_room(&keys, 1));
        assert(airplay_media_keys_record(&keys, id, 101));
        assert(airplay_media_keys_check(&keys, id, 101) == AIRPLAY_MEDIA_KEY_ACTIVE);
        airplay_media_keys_retire_type(&keys, 101);
        assert(airplay_media_keys_check(&keys, id, 101) == AIRPLAY_MEDIA_KEY_REJECTED);
    }
    /* Active streams are never evicted. */
    assert(airplay_media_keys_check(&keys, 1, 100) == AIRPLAY_MEDIA_KEY_ACTIVE);
    assert(airplay_media_keys_check(&keys, 2, 110) == AIRPLAY_MEDIA_KEY_ACTIVE);
    /* The most recent retired IDs stay blocked. */
    assert(airplay_media_keys_check(&keys, 1199, 101) == AIRPLAY_MEDIA_KEY_REJECTED);
#if defined(CONFIG_COREP4X_WIRELESS_CARPLAY) && CONFIG_COREP4X_WIRELESS_CARPLAY
    assert(keys.history_count==202);
    assert(airplay_media_keys_check(&keys,1000,101)==AIRPLAY_MEDIA_KEY_REJECTED);
    assert(!airplay_media_keys_record(&keys,1000,101));
    assert(keys.history_count==202);
    for (uint64_t id=1200;id<1257;++id) {
        assert(airplay_media_keys_record(&keys,id,101));
        airplay_media_keys_retire_type(&keys,101);
    }
    assert(keys.history_count==259); // 257 prompts plus main audio and screen.
    assert(airplay_media_keys_check(&keys,1000,101)==AIRPLAY_MEDIA_KEY_REJECTED);
    assert(airplay_media_keys_check(&keys,1199,101)==AIRPLAY_MEDIA_KEY_REJECTED);
#else
    /* Preserve the default profile's intentional retired-cache eviction. */
    assert(airplay_media_keys_check(&keys,1000,101)==AIRPLAY_MEDIA_KEY_NEW);
#endif
    /* Type change on a live ID is refused. */
    assert(airplay_media_keys_check(&keys, 1, 101) == AIRPLAY_MEDIA_KEY_REJECTED);
    /* Only active streams count against capacity. */
    airplay_media_keys_t full = {0};
    for (uint64_t id = 1; id <= AIRPLAY_MEDIA_KEYS_MAX; ++id) assert(airplay_media_keys_record(&full, id, 101));
    assert(!airplay_media_keys_have_room(&full, 1));
    assert(!airplay_media_keys_record(&full, 99, 101));
#if defined(CONFIG_COREP4X_WIRELESS_CARPLAY) && CONFIG_COREP4X_WIRELESS_CARPLAY
    assert(full.history_count==AIRPLAY_MEDIA_KEYS_MAX); // Failed admission consumes nothing.
#endif
    airplay_media_keys_retire_all(&full);
    assert(airplay_media_keys_have_room(&full, AIRPLAY_MEDIA_KEYS_MAX));
    assert(airplay_media_keys_record(&full, 99, 101));
    /* A new screen stream retires the previous one of its type. */
    airplay_media_keys_t screen = {0};
    assert(airplay_media_keys_record(&screen, 5, 110));
    assert(airplay_media_keys_record(&screen, 6, 110));
    assert(airplay_media_keys_check(&screen, 5, 110) == AIRPLAY_MEDIA_KEY_REJECTED);
#if defined(CONFIG_COREP4X_WIRELESS_CARPLAY) && CONFIG_COREP4X_WIRELESS_CARPLAY
    assert(!airplay_media_keys_record(&screen,5,110));
    assert(airplay_media_keys_check(&screen,6,110)==AIRPLAY_MEDIA_KEY_ACTIVE);
    exact_id_retirement(102); exact_id_retirement(100);
    same_type_audio_coexists(); screen_replaces_at_active_capacity();
    full_width_ids(); exact_history_capacity();
    printf("media keys CoreWireless: exact 4096-ID history, cache eviction, A/B/A retirement, coexistence and exhaustion passed (ledger=%zu bytes)\n",sizeof(keys));
#else
    airplay_media_keys_retire_id(&screen,6);
    assert(airplay_media_keys_check(&screen,6,110)==AIRPLAY_MEDIA_KEY_REJECTED);
    puts("media keys: 200 navigation prompts, eviction, capacity and reuse checks passed");
#endif
    return 0;
}
