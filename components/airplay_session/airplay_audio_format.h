// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <stdbool.h>
#include <stdint.h>
typedef enum { AIRPLAY_CODEC_PCM, AIRPLAY_CODEC_AAC_LC, AIRPLAY_CODEC_OPUS } airplay_audio_codec;
typedef struct { airplay_audio_codec codec; unsigned rate,channels,frames; } airplay_audio_format;
/* SETUP is one selected format bit, not the /info capability bitmask. RTP clock
 * and decoded PCM rate are equal here; no rescaling of natural audio timing. */
bool airplay_audio_format_get(uint64_t type,uint64_t mask,bool wireless,airplay_audio_format *out);
