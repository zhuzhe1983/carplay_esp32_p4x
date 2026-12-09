The six-byte `aac_lc_48k_stereo.au` is one genuine raw AAC-LC access unit
encoding silence, 48 kHz, two channels, 1024 samples. Its AudioSpecificConfig
is `11 90`. SHA-256:
`8a487dc722403a9dffef435b459f5afa999401a7623878ad7ab41eeb8ea0609b`.

It was independently generated with FFmpeg 9.0.2:

```sh
ffmpeg -hide_banner -loglevel error -f lavfi \
  -i 'anullsrc=r=48000:cl=stereo' -frames:a 3 -c:a aac -b:a 128k \
  -flags:a +bitexact -f adts silence.aac
```

The first ADTS frame was extracted using the ADTS 13-bit frame length; its
seven-byte ADTS transport header was removed once, leaving `21 10 04 60 8c 1c`.
This fixture was never produced by the packet module under test. Its six-byte
size is deliberately not aligned to four-byte stereo PCM samples.

`../generate_vectors.py` encrypts this fixture and independent payloads of
1, 5, 127 and 4060 bytes using PyCA cryptography 49.0.0 ChaCha20Poly1305.
It uses key `00..1f`, fixed RTP header `8060fffe0102030411223344`, a 12-byte
nonce containing four zero bytes followed by the little-endian counter, and
AAD `0102030411223344`. The checked-in golden vectors are therefore an
independent implementation's fixed expected output. The C tests do not call
an encoder or invoke the generator. These tests establish transport byte
preservation, not subjective decoder or speaker quality.
