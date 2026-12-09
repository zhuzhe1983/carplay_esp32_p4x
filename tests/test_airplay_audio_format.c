// SPDX-License-Identifier: GPL-3.0-or-later
#include "airplay_audio_format.h"
#include <assert.h>
#include <stdio.h>
int main(void) {
    airplay_audio_format f;
    assert(airplay_audio_format_get(100,0x8000,false,&f) && f.codec==AIRPLAY_CODEC_PCM && f.rate==48000 && f.channels==2);
    assert(airplay_audio_format_get(101,0x40,false,&f) && f.rate==24000 && f.channels==1);
    const unsigned rates[]={16000,24000,48000};
    for(unsigned i=0;i<3;++i) {
        assert(airplay_audio_format_get(100,UINT64_C(0x10000000)<<i,true,&f));
        assert(f.codec==AIRPLAY_CODEC_OPUS && f.rate==rates[i] && f.channels==1 && f.frames==rates[i]/50);
        assert(!airplay_audio_format_get(100,UINT64_C(0x10000000)<<i,false,&f) && !f.rate);
    }
    assert(airplay_audio_format_get(102,0x800000,true,&f) && f.codec==AIRPLAY_CODEC_AAC_LC && f.rate==48000 && f.channels==2 && f.frames==1024);
    assert(airplay_audio_format_get(102,0x400000,true,&f) && f.rate==44100);
    assert(!airplay_audio_format_get(102,0x800000,false,&f));
    assert(!airplay_audio_format_get(103,0x800000,true,&f));
    assert(!airplay_audio_format_get(102,0x8000,true,&f));
    assert(!airplay_audio_format_get(100,0x70000000,true,&f));
    assert(!airplay_audio_format_get(100,0x800000,true,&f));
    assert(!airplay_audio_format_get(100,UINT64_MAX,true,&f));
    puts("Audio SETUP: PCM, compressed format bits, RTP clock and invalid combinations passed");
}
