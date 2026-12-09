# Authenticated compressed AirPlay audio packets

This component opens complete UDP audio datagrams for the existing audio
owner. It returns the exact raw AAC access unit or Opus packet to that owner's
configured decoder. It does not advertise codecs, parse SETUP, derive keys,
create sockets or tasks, or implement buffered TCP type 103.

The fixed open-source references distinguish ordinary high audio **102 over
UDP** from enhanced buffered audio **103 over TCP**. Type 102 must not be
implemented by reusing type 103's TCP length prefix.

## Wire facts and source provenance

The packet layout is `[RTP 12][ciphertext N][Poly1305 tag 16][nonce suffix 8]`.
The ChaCha20-Poly1305 nonce is four zero bytes followed by the exact suffix.
The suffix represents a little-endian u64. AAD is exactly RTP bytes 4–11:
timestamp and SSRC. The RTP header must be fixed version 2 (`wire[0]=0x80`),
without CSRC, extension or padding. Timestamp and SSRC are big endian.

These boundaries are backed by
[PlayPort AudioStream.kt](https://github.com/youcci/playport/blob/9a0882dd0ffe48e467b59d58b12d81391df55ade/protocol/src/main/java/com/shilapi/xcertplay/airplay/AudioStream.kt#L22)
and [LIVI stream.rs:88–121](https://github.com/f-io/LIVI/blob/6f08c8c82634d3ec661b164df91d191c984267bf/native/crates/livi-audio/src/stream.rs#L88).

The raw AAC payload has neither ADTS nor RFC3640 AU headers. LIVI
[reframe_aac:229–240](https://github.com/f-io/LIVI/blob/6f08c8c82634d3ec661b164df91d191c984267bf/native/crates/livi-audio/src/stream.rs#L229)
adds RFC3640 headers later for GStreamer. DiPlay's
[AndroidMediaSink AAC/Opus paths](https://github.com/shihabal3amri/DiPlay/blob/bf1238ee49dde1f23dd0b8ced1f46893107095f8/shared/src/main/java/com/shilapi/xcertplay/media/AndroidMediaSink.kt#L2440)
take RTP bytes 12 onward directly, adding ADTS only for its Android decoder.
This component does not copy either decoder's extra framing onto the wire.

RTP sequence, marker and payload type are outside the AAD. Their values are
reported as clear metadata and are not authenticated identity or replay
evidence. The actual RTP payload type is independent of the SETUP stream
type: LIVI's [packet fixture uses PT 96](https://github.com/f-io/LIVI/blob/6f08c8c82634d3ec661b164df91d191c984267bf/native/crates/livi-audio/src/stream.rs#L303).

For ordinary 100/101/102, the owner obtains the receive key from completed
Pair-Verify using HKDF-SHA512, salt `DataStream-Salt` plus the unsigned decimal
`streamConnectionID`, info `DataStream-Output-Encryption-Key`, length 32.
See [PlayPort CarPlayMediaEngine dataStreamKey](https://github.com/youcci/playport/blob/9a0882dd0ffe48e467b59d58b12d81391df55ade/protocol/src/main/java/com/shilapi/xcertplay/airplay/CarPlayMediaEngine.kt#L362).
The repository's pairing wrapper owns that derivation. Type 103's direct
SETUP `shk` key and TCP/clock/flush controls are a separate implementation,
as shown in [DiPlay BufferedAudioStream](https://github.com/shihabal3amri/DiPlay/blob/bf1238ee49dde1f23dd0b8ced1f46893107095f8/shared/src/main/java/com/shilapi/xcertplay/airplay/BufferedAudioStream.kt#L383).

## Integration contract

Include `airplay_compressed_packet.h` and add `airplay_compressed_audio` to
the consuming component's dependencies. Create one receiver with each
verified stream receive key. Keep the receiver on an idempotent active SETUP;
the owner must prevent a retired key epoch from being recreated. Serialize
open and destroy with audio stream teardown. There are no background callbacks
to quiesce. Destroy wipes the entire receiver, including the cipher key.

Call `airplay_compressed_packet_open` once per complete datagram. On success,
decode `packet.payload` with `packet.payload_size`, using the validated SETUP
codec, sample rate, channels and actual ASC where supplied. The timestamp is
an RTP sample position for the owner's generation-aware PCM sink. Compressed
data must never enter a PCM sink directly. The payload pointer borrows the
caller's in-place wire buffer, so decode before reusing that buffer.

There is a hard 4096-byte wire maximum, a fixed 36-byte overhead and a minimum
one-byte payload. Variable compressed payload lengths do not have PCM sample
alignment. No allocation occurs while opening packets. The owner can keep the
packet buffer and long output queues in PSRAM. The small cipher state is
allocated explicitly in internal 8-bit SRAM on ESP; it is 256 bytes under the
current ESP32-P4 compile configuration. The component does not place task
stacks in PSRAM or RTC memory.

A local 64-nonce sliding replay window accepts each authenticated counter
once, including out-of-order counters up to 63 behind the highest counter.
Counters at least 64 behind are discarded. Counter rollover does not start a
new epoch. Only successful authentication advances the window. This is an
explicit receiver policy, not a sourced requirement that RTP arrive in order.
The owner may drop authenticated packets later for decoder or sink reasons;
their nonces remain consumed.

Any failure clears the output metadata. Authentication and replay failures
also wipe the payload area, including any provisional decrypted bytes. Format
errors leave ciphertext unchanged. The receiver remains usable after a bad
datagram. Caller-owned packet storage is bounded and never retained internally.

## Validation

```sh
cmake -S components/airplay_compressed_audio/portable-tests \
  -B /tmp/corep4x-compressed-audio-tests \
  -DIDF_MBEDTLS=/Users/zhuzhe/.espressif/frameworks/esp-idf-v5.5.3/components/mbedtls/mbedtls
cmake --build /tmp/corep4x-compressed-audio-tests -j 4
ctest --test-dir /tmp/corep4x-compressed-audio-tests --output-on-failure
```

Tests use checked-in independent PyCA AEAD vectors and a real FFmpeg raw AAC
fixture; they do not round-trip a packet encoder from this implementation.
They cover byte-exact AAC, odd and maximum lengths, all authenticated byte
positions, nonce replay/reorder boundaries, unsigned counter limits, every
truncation of a fixture, all invalid first-header bytes, wrong keys, and output
clearing. ASan and UBSan are enabled. The deliberately unauthenticated RTP
sequence/marker/PT fields have a separate limitation test.

A standalone object compile with existing ESP32-P4 SDK flags passed without a
full firmware build. GCC `-fstack-usage` reports direct function stack use of
64 bytes for `packet_open` and 16 bytes for create/destroy. These numbers exclude
Mbed TLS callees, decoder work and runtime high-water measurements. The owner
must retain an internal-stack media task and measure the complete integrated
path on hardware; no hardware, full build or speaker validation was done here.

## License and attribution

GPL-3.0-or-later; see the repository `LICENSE` and this component's `NOTICE`.

Based on LIVI by Lasse Heitgres (https://github.com/f-io/LIVI).

Wire interoperability was cross-checked against the fixed PlayPort, LIVI and
DiPlay commits linked above. PlayPort derives from DiPlay/xcertplay. Retain the
LIVI attribution in product documentation and appropriate legal notices as
required by its NOTICE.
