#!/usr/bin/env python3
"""Verify provenance and waveform with independent host AAC/Opus decoders.

This checks the test material, not Espressif binary behavior.
"""
import array
import ctypes
import hashlib
import json
import math
from pathlib import Path
import subprocess
import sys

ROOT = Path(__file__).resolve().parent / "fixtures"
metadata = json.loads((ROOT / "provenance.json").read_text())
groups = {}
for item in metadata["cases"]:
    raw = (ROOT / item["name"]).read_bytes()
    assert len(raw) == item["bytes"]
    assert hashlib.sha256(raw).hexdigest() == item["sha256"]
    groups.setdefault((item["codec"], item["rate"], item["channels"]), []).append((item, raw))

libdir = subprocess.check_output(["pkg-config", "--variable=libdir", "opus"], text=True).strip()
lib = ctypes.CDLL(str(Path(libdir) / "libopus.dylib"))
lib.opus_decoder_create.restype = ctypes.c_void_p
lib.opus_decoder_create.argtypes = [ctypes.c_int32,ctypes.c_int,ctypes.POINTER(ctypes.c_int)]
lib.opus_decode.restype = ctypes.c_int
lib.opus_decode.argtypes = [ctypes.c_void_p,ctypes.POINTER(ctypes.c_ubyte),ctypes.c_int32,
                          ctypes.POINTER(ctypes.c_int16),ctypes.c_int,ctypes.c_int]
lib.opus_decoder_destroy.argtypes = [ctypes.c_void_p]
for (codec, rate, channels), frames in groups.items():
    samples = frames[0][0]["samples_per_channel"]
    if codec.startswith("AAC"):
        joined = bytearray()
        index = 3 if rate == 48000 else 4
        for _, raw in frames:
            length = len(raw) + 7
            joined.extend([255,241,(1<<6)|(index<<2)|(channels>>2),
                           ((channels&3)<<6)|((length>>11)&3),(length>>3)&255,((length&7)<<5)|31,252])
            joined.extend(raw)
        decoded = subprocess.run(["ffmpeg","-hide_banner","-loglevel","error","-f","aac","-i","pipe:0",
                                  "-f","s16le","-acodec","pcm_s16le","pipe:1"],
                                 input=bytes(joined),capture_output=True,check=True).stdout
        assert len(decoded) == len(frames) * samples * channels * 2, (rate,len(decoded))
        pcm = array.array("h", decoded[-samples * channels * 2:])
        if sys.byteorder != "little": pcm.byteswap()
    else:
        error = ctypes.c_int()
        decoder = lib.opus_decoder_create(rate,channels,ctypes.byref(error))
        assert decoder and error.value == 0
        try:
            for _, raw in frames:
                packet = (ctypes.c_ubyte * len(raw)).from_buffer_copy(raw)
                output = (ctypes.c_int16 * (samples * channels))()
                actual = lib.opus_decode(decoder,packet,len(raw),output,samples,0)
                assert actual == samples, (rate,actual,samples)
            pcm = output
        finally:
            lib.opus_decoder_destroy(decoder)
    mono = list(pcm)[::channels]
    rms = math.sqrt(sum(value * value for value in mono) / samples)
    crossings = sum(a <= 0 < b for a,b in zip(mono,mono[1:]))
    assert rms > 100
    assert samples * 600 // rate <= crossings <= samples * 1400 // rate + 1
    print(f"PASS independent fixture decode: {codec}, {rate} Hz, {channels} ch, {samples} samples/frame, "
          f"last-frame RMS {rms:.1f}, positive crossings {crossings}")
