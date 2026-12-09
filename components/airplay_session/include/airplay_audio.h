/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once
#include "airplay_bplist.h"
#include "airplay_rtsp_pairing.h"
#include "lwip/sockets.h"
/* peer: the phone's RTSP address, used to send the microphone uplink to its dataPort. */
bool airplay_audio_start(const airplay_rtsp_pairing_t *pairing,
    const airplay_bplist_doc_t *doc,airplay_bplist_object_t stream,
    const struct sockaddr_storage *peer,socklen_t peer_length,
    airplay_stream_ports_t *ports);
void airplay_audio_stop(unsigned type);
/* The phone's duckAudio (true) / unduckAudio (false) around navigation prompts. */
void airplay_audio_duck(bool ducked);

/* Called by the stopped wireless service owner before advertising formats.
 * Preallocates the internal codec worker stack and runs synthetic codec tests;
 * never writes speaker/I2S audio. Fails closed if any advertised path fails. */
esp_err_t airplay_audio_prepare_wireless(void);

bool airplay_audio_stream_active(uint64_t connection_id,unsigned type);
