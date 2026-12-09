#!/usr/bin/env python3
"""Package CoreP4X build files for M5Burner, never device flash/readbacks."""
import argparse
import hashlib
import json
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import zipfile

ROOT = Path(__file__).resolve().parents[1]
PUBLIC_AUTH_HASHES = {
    'identity.pk8': 'bd50eda2d8dd95a8464440f1aebca7068dcab46a2461ecaf826c7f98f5621a75',
    'certificate.p7b': '634a93dd6c4338080524025411752597ecb828591839cd062a8292fd7e9e844e',
    'certificate.der': '58d50d668e5fb0a249dfcec0997019b8d28db3afcc3b6dad31ae1cf41e895a16',
}


def digest(data):
    return hashlib.sha256(data).hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--build-dir', type=Path, default=ROOT / 'build-corep4x')
    parser.add_argument('--output', type=Path)
    args = parser.parse_args()
    build = args.build_dir.resolve()
    config = (build / 'sdkconfig').read_text()
    settings = dict(line.split('=', 1) for line in config.splitlines()
                    if line.startswith('CONFIG_') and '=' in line)
    for required in ('CONFIG_BOARD_M5STACK_COREP4X', 'CONFIG_CACHE_L2_CACHE_128KB',
                     'CONFIG_COMPILER_OPTIMIZATION_PERF'):
        if settings.get(required) != 'y':
            raise RuntimeError('Unexpected CoreP4X configuration: ' + required)
    for forbidden in ('CONFIG_SILA_BOARD_DIAGNOSTICS', 'CONFIG_ESP_SYSTEM_ALLOW_RTC_FAST_MEM_AS_HEAP'):
        if settings.get(forbidden) == 'y':
            raise RuntimeError('Not a release configuration: ' + forbidden)
    description = json.loads((build / 'project_description.json').read_text())
    if description['target'] != 'esp32p4' or description['git_revision'] != 'v5.5.3':
        raise RuntimeError('Expected ESP32-P4 / ESP-IDF v5.5.3')
    version = (ROOT / 'config/corep4x.version.txt').read_text().strip()
    output = (args.output or ROOT / 'artifacts/releases/corep4x' / ('v' + version)).resolve()
    if description['project_version'] != version:
        raise RuntimeError('Build and source versions differ')
    if 'TAB5_SOFTWARE_AUTH:BOOL=ON' not in (build / 'CMakeCache.txt').read_text():
        raise RuntimeError('The release requires the shared software-auth build')
    wireless = settings.get('CONFIG_COREP4X_WIRELESS_CARPLAY') == 'y'
    if wireless and settings.get('CONFIG_COREP4X_USB_BT_PROBE') != 'y':
        raise RuntimeError('Wireless CarPlay requires the USB Bluetooth transport')
    for name, expected in PUBLIC_AUTH_HASHES.items():
        if digest((ROOT / 'secrets/mfi' / name).read_bytes()) != expected:
            raise RuntimeError('Identity is not the already published shared material: ' + name)
    flasher = json.loads((build / 'flasher_args.json').read_text())
    expected_offsets = {'bootloader': 0x2000, 'partition-table': 0x8000, 'app': 0x20000}
    if len(flasher['flash_files']) != 3:
        raise RuntimeError('Unexpected flash files; device data must not be packaged')
    segments = []
    for kind, offset in expected_offsets.items():
        item = flasher[kind]
        path = (build / item['file']).resolve()
        if int(item['offset'], 0) != offset or not path.is_relative_to(build):
            raise RuntimeError('Unexpected build segment: ' + kind)
        data = path.read_bytes()
        segments.append((kind, offset, path, data))
    table = segments[1][3]
    records = {}
    for i in range(0, len(table), 32):
        if table[i:i + 2] != b'\xaa\x50':
            break
        _, typ, sub, offset, size, label, flags = struct.unpack('<HBBII16sI', table[i:i + 32])
        records[label.split(b'\0')[0].decode()] = (typ, sub, offset, size)
    if records != {'nvs': (1, 2, 0x9000, 0x6000), 'phy_init': (1, 1, 0xf000, 0x1000),
                   'factory': (0, 0, 0x20000, 0xfe0000)}:
        raise RuntimeError('The CoreP4X factory layout does not match')
    app = segments[2][3]
    if len(app) > records['factory'][3]:
        raise RuntimeError('Application exceeds its partition')
    if app[32:36] != bytes.fromhex('3254cdab') or app[48:80].split(b'\0')[0].decode() != version:
        raise RuntimeError('Invalid application version descriptor')
    if (ROOT / 'secrets/mfi/identity.pk8').read_bytes() not in app:
        raise RuntimeError('The requested shared identity is absent from the application')
    output.mkdir(parents=True, exist_ok=True)
    stem = f'carplay-corep4x-stackchan-v{version}'
    merged = output / (stem + '-full.bin')
    command = [sys.executable, '-m', 'esptool', '--chip', 'esp32p4', 'merge_bin',
               '--output', str(merged), '--target-offset', '0x0',
               '--flash_mode', 'dio', '--flash_freq', '80m', '--flash_size', '16MB']
    for _, offset, path, _ in segments:
        command.extend((hex(offset), str(path)))
    subprocess.run(command, check=True)
    full = merged.read_bytes()
    for kind, offset, _, data in segments:
        if full[offset:offset + len(data)] != data:
            raise RuntimeError('Merged image changed a segment: ' + kind)
    if full[0x9000:0x10000] != b'\xff' * 0x7000:
        raise RuntimeError('NVS/PHY gap is not blank')
    guide = ROOT / 'docs/releases' / f'corep4x-v{version}.md'
    shutil.copyfile(guide, output / 'README.md')
    shutil.copyfile(ROOT / 'artifacts/corep4x-burner-cover.png', output / 'cover.png')
    for name in ('LICENSE', 'THIRD_PARTY_NOTICES.md'):
        shutil.copyfile(ROOT / name, output / name)
    # A complete source snapshot without .git, build output, device logs,
    # private configuration, backups, browser state, or unrelated local docs.
    roots = ('components', 'board_components', 'main', 'config', 'scripts', 'tests',
             'licenses', 'external/openh264')
    paths = []
    for directory in roots:
        paths.extend(p for p in (ROOT / directory).rglob('*') if p.is_file()
                     and not any(part.startswith('.') or part == '__pycache__' or part.endswith('.dSYM')
                                 for part in p.relative_to(ROOT).parts)
                     and p.suffix not in ('.pyc', '.o', '.a', '.log'))
    for name in ('CMakeLists.txt', 'sdkconfig.defaults', 'dependencies.lock', 'version.txt',
                 'LICENSE', 'THIRD_PARTY_NOTICES.md'):
        paths.append(ROOT / name)
    for name in (*PUBLIC_AUTH_HASHES, 'README.md', 'SHA256SUMS'):
        paths.append(ROOT / 'secrets/mfi' / name)
    source = output / (stem + '-source.zip')
    prefix = stem + '-source/'
    hashes = {}
    with zipfile.ZipFile(source, 'w', zipfile.ZIP_DEFLATED, compresslevel=9) as archive:
        for path in sorted(set(paths)):
            if path.is_symlink():
                raise RuntimeError('Source snapshot contains a symlink: ' + str(path))
            rel = path.relative_to(ROOT).as_posix()
            data = path.read_bytes()
            archive.writestr(prefix + rel, data)
            hashes[rel] = digest(data)
        for rel, data in {
            'README.md': guide.read_bytes(),
            'docs/corep4x-stackchan.md': guide.read_bytes(),
            'docs/软件认证接入.md': (ROOT / 'docs/软件认证接入.md').read_bytes(),
            'docs/corep4x-wireless-carplay.md': (ROOT / 'docs/corep4x-wireless-carplay.md').read_bytes(),
            'config/corep4x.release.sdkconfig': config.encode(),
        }.items():
            archive.writestr(prefix + rel, data)
            hashes[rel] = digest(data)
        archive.writestr(prefix + 'SOURCE-SHA256.json', json.dumps(hashes, indent=2) + '\n')
    manifest = {
        'version': version, 'hardware': 'M5Stack CoreP4X ESP32-P4 + optional StackChan Body; wireless requires C6 AddOn + CSR8510 USB adapter',
        'channel': 'release', 'target': 'esp32p4', 'idf': description['git_revision'],
        'flash_offset': '0x0', 'flash_size': '16MB', 'flash_mode': 'dio', 'flash_freq': '80m',
        'clean_nvs': True, 'device_readback_included': False, 'wireless_carplay': wireless,
        'tested_bluetooth_adapter': {'model': 'V-BTD05', 'chip': 'CSR8510',
                                    'product_url': 'https://www.vck.com.cn/?list_6/67.html',
                                    'port': 'CoreP4X USB-A Host'} if wireless else None,
        'wireless_wifi': 'M5Stack C6 AddOn, 2.4GHz AP' if wireless else None,
        'shared_public_identity': PUBLIC_AUTH_HASHES,
        'source_snapshot': source.name, 'source_sha256': digest(source.read_bytes()),
        'binary': merged.name, 'binary_sha256': digest(full), 'binary_bytes': len(full),
        'segments': [{'kind': k, 'offset': hex(o), 'bytes': len(d), 'sha256': digest(d)}
                     for k, o, _, d in segments],
    }
    (output / 'manifest.json').write_text(json.dumps(manifest, ensure_ascii=False, indent=2) + '\n')
    files = sorted(p for p in output.iterdir() if p.is_file() and p.name != 'SHA256SUMS')
    (output / 'SHA256SUMS').write_text(''.join(digest(p.read_bytes()) + '  ' + p.name + '\n' for p in files))
    print(json.dumps({'output': str(output), 'image_sha256': digest(full), 'image_bytes': len(full),
                      'source_files': len(hashes), 'source_bytes': source.stat().st_size}, indent=2))


if __name__ == '__main__':
    try:
        main()
    except (RuntimeError, KeyError, OSError, ValueError, subprocess.CalledProcessError) as exc:
        sys.exit('CoreP4X packaging failed: ' + str(exc))
