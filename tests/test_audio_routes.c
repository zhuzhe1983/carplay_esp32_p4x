/* Exercise the real route adapter with a generation-aware playback mock. */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "audio_output.h"
#include "airplay_audio_sink.h"

static airplay_audio_sink routes;
static uint64_t playing[4];
static unsigned last_lane;

bool airplay_audio_install_sink(const airplay_audio_sink *sink) { routes=*sink; return true; }
esp_err_t tab5_audio_start(unsigned lane,uint64_t generation,uint32_t rate,unsigned channels) {
    assert(lane<TAB5_AUDIO_LANES && lane<4 && rate && channels);
    playing[lane]=generation; last_lane=lane; return ESP_OK;
}
void tab5_audio_stop(unsigned lane,uint64_t generation) {
    if(playing[lane]==generation) playing[lane]=0;
}
bool tab5_audio_submit(unsigned lane,uint64_t generation,uint32_t timestamp,const uint8_t *p,size_t n,bool big) {
    (void)timestamp; (void)p; (void)n; assert(big);
    return playing[lane]==generation;
}
void tab5_audio_duck(bool on) { (void)on; }
esp_err_t tab5_mic_start(void) { return ESP_OK; }
void tab5_mic_stop(void) {}
size_t tab5_mic_read(unsigned rate,int16_t *samples,size_t frames) {
    (void)rate; memset(samples,0,frames*sizeof(*samples)); return frames;
}
static bool write_audio(uint64_t generation) {
    const uint8_t pcm[4]={0}; return routes.write(generation,0,pcm,sizeof(pcm));
}
int main(void) {
    assert(tab5_audio_routes_init()==ESP_OK);
    uint64_t main=routes.open(100,48000,2); assert(main && last_lane==0);
    uint64_t nav=routes.open(101,24000,1); assert(nav && last_lane==1);
    assert(write_audio(main) && write_audio(nav));
    uint64_t replacement=routes.open(100,16000,1);
    assert(!write_audio(main) && write_audio(replacement));
    routes.close(main); assert(write_audio(replacement));
    routes.close(replacement); routes.close(nav);
#if CONFIG_COREP4X_WIRELESS_CARPLAY
    /* The phone can retain the AAC music SETUP while Siri/calls use type100.
     * Closing/replacing speech must leave the original music token usable. */
    uint64_t music=routes.open(102,48000,2);
    uint64_t speech=routes.open(100,24000,1);
    nav=routes.open(101,24000,1);
    assert(write_audio(music) && write_audio(speech) && write_audio(nav));
    routes.close(speech);
    assert(write_audio(music) && write_audio(nav));
    uint64_t new_music=routes.open(102,48000,2);
    assert(!write_audio(music) && write_audio(new_music));
    routes.close(music); assert(write_audio(new_music));
    routes.close(new_music); routes.close(nav);
#endif
    puts("PASS real audio routes: concurrent streams, replacement and stale close isolation");
}
