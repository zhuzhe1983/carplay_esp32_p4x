// SPDX-License-Identifier: GPL-3.0-or-later
// Compressed format bits: pinned DiPlay bf1238ee / PlayPort 9a0882dd.
#include "airplay_audio_format.h"
#include <string.h>
bool airplay_audio_format_get(uint64_t type,uint64_t mask,bool wireless,airplay_audio_format *out)
{
    if(!out) return false;
    memset(out,0,sizeof(*out));
    if(type==100 || type==101) {
        static const unsigned rates[]={8000,16000,24000,32000,44100,48000};
        static const uint64_t mono[]={4,0x10,0x40,0x100,0x400,0x4000};
        for(unsigned i=0;i<6;++i) {
            if(mask==mono[i] || mask==mono[i]*2) {
                *out=(airplay_audio_format){AIRPLAY_CODEC_PCM,rates[i],mask==mono[i]?1u:2u,0};
                return true;
            }
        }
        if(wireless) {
            static const unsigned opus_rates[]={16000,24000,48000};
            for(unsigned i=0;i<3;++i) if(mask==(UINT64_C(0x10000000)<<i)) {
                *out=(airplay_audio_format){AIRPLAY_CODEC_OPUS,opus_rates[i],1,opus_rates[i]/50};
                return true;
            }
        }
    } else if(wireless && type==102 && (mask==0x400000 || mask==0x800000)) {
        *out=(airplay_audio_format){AIRPLAY_CODEC_AAC_LC,mask==0x400000?44100u:48000u,2,1024};
        return true;
    }
    return false;
}
