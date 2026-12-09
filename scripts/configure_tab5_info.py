#!/usr/bin/env python3
"""Normalize checked-in capability templates to implemented Sila features.
Run with --check in CI; no network or device access.
"""
import argparse
import plistlib
from pathlib import Path
ROOT = Path(__file__).resolve().parents[1]
ASSETS = ROOT / 'components/airplay_software_provider/assets'
# PCM s16 format bits (DiPlay AirPlayInfoPlist.kt, 48 kHz entertainment rate).
PCM_VOICE = 0x3fc                      # 8/16/24/32 kHz, mono and stereo
PCM = PCM_VOICE | 0xc000               # plus 48 kHz mono and stereo
PCM_MONO = 0x154 | 0x4000              # 8/16/24/32/48 kHz mono
PCM_MONO_IN = 0x54 | 0x4000            # microphone: 8/16/24/48 kHz mono (whole fractions of 48 kHz)
# Declaring a microphone input is what makes the iPhone route CarPlay audio to the
# receiver (DiPlay issue #288). No Opus or AAC: only PCM is implemented.
AUDIO = [  # (type, audioType, output formats, input formats)
    (100, 'compatibility', PCM, PCM_MONO_IN),
    (101, 'compatibility', PCM, None),
    (100, 'default', PCM, PCM_MONO_IN),
    (100, 'alert', PCM, None),
    (100, 'media', PCM, None),
    (100, 'telephony', PCM_MONO, PCM_MONO_IN),
    (100, 'speechRecognition', PCM_MONO, PCM_MONO_IN),
    (101, 'default', PCM, None),
]
LATENCIES = [(100, None), (100, 'default'), (100, 'media'), (100, 'telephony'),
             (100, 'speechRecognition'), (100, 'alert'), (101, None), (101, 'default')]

def touch_descriptor(width, height):
    # Byte layout matches airplay_hid_touch_descriptor_build() in
    # components/airplay_control/airplay_hid_descriptor.c. The C identity
    # validator compares both contact records against these logical maxima.
    if not 0 < width <= 65535 or not 0 < height <= 65535:
        raise ValueError('Touch descriptor dimensions must fit positive uint16 values')
    application = bytes.fromhex('05 0d 09 04 a1 01')
    finger = bytes.fromhex('05 0d 09 22 a1 02 09 38 75 08 95 01 81 02 '
                           '15 00 25 01 09 33 75 01 95 01 81 02 95 07 81 03')
    x_axis = (bytes.fromhex('05 01 26') + width.to_bytes(2, 'little') +
              bytes.fromhex('09 30 75 10 95 01 81 02'))
    y_axis = bytes([0x26]) + height.to_bytes(2, 'little') + bytes.fromhex('09 31 81 02 c0')
    descriptor = application + (finger + x_axis + y_axis) * 2 + bytes([0xc0])
    assert len(descriptor) == 109  # AIRPLAY_HID_TOUCH_DESCRIPTOR_BYTES
    return descriptor

def normalize(d):
    d['name'] = 'Sila CarPlay'
    d['model'] = 'Sila P4C5 6.2in'
    d['manufacturer'] = 'Sila CarPlay project'
    d['displays'] = [d['displays'][0]]
    # Approximate active dimensions in millimeters for the 6.2-inch wide panel.
    # Keep this ratio in sync with video_profiles_generated.h / touch reports.
    d['displays'][0]['widthPhysical'] = 149
    d['displays'][0]['heightPhysical'] = 53
    d['hidDevices'][0]['name'] = 'Sila touchscreen'
    display = d['displays'][0]
    touch = d['hidDevices'][0]
    if touch['displayUUID'] != display['uuid']:
        raise ValueError('Main touchscreen must reference the main display UUID')
    # Same integer layout-height calculation as carplay_video_profile_touch_height().
    touch_height = display['widthPixels'] * 53 // 149
    touch['hidDescriptor'] = touch_descriptor(display['widthPixels'], touch_height)
    d['extendedFeatures'] = ['vocoderInfo', 'enhancedRequestCarUI']
    formats = []
    for kind, usage, output, inputs in AUDIO:
        entry = dict(type=kind, audioType=usage, audioOutputFormats=output)
        if inputs is not None:
            entry['audioInputFormats'] = inputs
        formats.append(entry)
    d['audioFormats'] = formats
    latencies = []
    for kind, usage in LATENCIES:
        entry = dict(type=kind, inputLatencyMicros=0, outputLatencyMicros=0)
        if usage is not None:
            entry['audioType'] = usage
        latencies.append(entry)
    d['audioLatencies'] = latencies
    # CarPlay home-screen icon; tapping it sends requestUI, which opens the
    # local settings page (volume, brightness).
    d['oemIconVisible'] = True
    d['oemIconLabel'] = 'Sila 设置'
    d['oemIcons'] = [dict(imageData=(ASSETS / 'oem_settings.png').read_bytes(),
                          widthPixels=128, heightPixels=128, prerendered=True)]
    return d

def corep4x_template(size, fps, physical_mm=47, wireless=False):
    d = normalize(plistlib.loads((ASSETS / 'info_240.plist').read_bytes()))
    d.update(name='CoreP4X CarPlay', model='M5Stack CoreP4X', manufacturer='Sila CarPlay project')
    d['oemIconLabel'] = 'CoreP4X 设置'
    display = d['displays'][0]
    display.update(widthPhysical=physical_mm, heightPhysical=physical_mm,
                   widthPixels=size, heightPixels=size, maxFPS=fps)
    for area in display['viewAreas']:
        area.update(widthPixels=size, heightPixels=size)
        area['safeArea'].update(widthPixels=size, heightPixels=size)
    d['hidDevices'][0].update(name='CoreP4X touchscreen', hidDescriptor=touch_descriptor(size, size))
    if wireless:
        # Apple WWDC16/722 8:31: wireless requires compressed audio. Schema:
        # PlayPort9a0882dd AirPlayInfoPlist.audioFormats/audioLatencies.
        # Only paired with actual AAC-LC48k stereo + Opus16/24/48k mono codecs.
        opus = 0x70000000
        for entry in d['audioFormats']:
            if (entry['type'] == 100 and entry['audioType'] in
                ('default', 'alert', 'telephony', 'speechRecognition')) or (
                entry['type'] == 101 and entry['audioType'] == 'default'):
                entry['audioOutputFormats'] |= opus
                if 'audioInputFormats' in entry:
                    entry['audioInputFormats'] |= opus
        d['audioFormats'].append(dict(type=102, audioType='media', audioOutputFormats=0x800000))
        d['audioLatencies'].append(dict(type=102, inputLatencyMicros=0,
                                        outputLatencyMicros=0, audioType='default'))
    return d


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--check', action='store_true')
    check = parser.parse_args().check
    for path in sorted(ASSETS.glob('info*.plist')):
        original = plistlib.loads(path.read_bytes())
        expected = normalize(plistlib.loads(path.read_bytes()))
        if check:
            assert original == expected, f'{path}: capability mismatch'
            assert len(original['displays']) == 1
            assert len(path.read_bytes()) <= 3500  # AIRPLAY_RTSP_SESSION_INFO_MAX_BYTES
        else:
            path.write_bytes(plistlib.dumps(expected, fmt=plistlib.FMT_BINARY, sort_keys=False))
    core_dir = ASSETS / 'corep4x'
    if not check:
        core_dir.mkdir(exist_ok=True)
    for size, fps in [(320, 16), (400, 16), (480, 16)]:
        # Smaller reported physical size requests a larger interface. iOS owns
        # the final layout and may clamp these experimental scale choices.
        for suffix, mm in [('', 47), ('_large', 38), ('_xlarge', 31)]:
            path = core_dir / f'info_{size}{suffix}.plist'
            expected = corep4x_template(size, fps, mm)
            if check:
                assert plistlib.loads(path.read_bytes()) == expected, f'{path}: capability mismatch'
                assert len(path.read_bytes()) <= 3500
            else:
                path.write_bytes(plistlib.dumps(expected, fmt=plistlib.FMT_BINARY, sort_keys=False))
            wireless_path = core_dir / f'info_{size}{suffix}_wireless.plist'
            wireless_expected = corep4x_template(size, fps, mm, wireless=True)
            if check:
                assert plistlib.loads(wireless_path.read_bytes()) == wireless_expected
                assert len(wireless_path.read_bytes()) <= 3500
            else:
                wireless_path.write_bytes(plistlib.dumps(wireless_expected, fmt=plistlib.FMT_BINARY, sort_keys=False))
    print('CoreP4X templates: wired PCM preserved; wireless AAC-LC48k/Opus16,24,48k mono')
    print('Sila capability templates: 149:53 wide screen and matching two-contact HID, PCM with microphone input, settings icon')

if __name__ == '__main__':
    main()
