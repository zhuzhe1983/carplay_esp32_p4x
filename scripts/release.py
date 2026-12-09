#!/usr/bin/env python3
"""构建或打包 Sila P4C5 固件，始终保留原固件的 NVS 和资源分区。"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shlex
import shutil
import struct
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
UPSTREAM_URL = 'https://github.com/sky18Dragon/CarPlay-Tab5'
UPSTREAM_REV = '82b7f5882f449429d0248d8648cd60edc7b5d7f6'


def run(*args, capture=False):
    return subprocess.run(args, cwd=ROOT, check=True, text=True,
                          stdout=subprocess.PIPE if capture else None).stdout


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def parse_config(path):
    return dict(line.split('=', 1) for line in path.read_text().splitlines()
                if line.startswith('CONFIG_') and '=' in line)


def partitions(path):
    """读取实际构建的分区二进制，不用可能已经改动的源 CSV 猜测布局。"""
    result = {}
    data = path.read_bytes()
    for offset in range(0, len(data), 32):
        record = data[offset:offset + 32]
        if record[:2] != b'\xaa\x50':
            break
        _, kind, subtype, address, size, label, flags = struct.unpack('<HBBII16sI', record)
        name = label.split(b'\0', 1)[0].decode('utf-8')
        result[name] = {'type': kind, 'subtype': subtype, 'offset': address,
                        'size': size, 'flags': flags}
    if not result:
        raise RuntimeError('构建分区表没有有效条目')
    return result


def resolve_build_file(build, name):
    path = Path(name)
    if not path.is_absolute():
        path = build / path
    path = path.resolve()
    if not path.is_file():
        raise RuntimeError(f'构建产物不存在：{path}')
    return path


def package(build, output, auth, version):
    description_path = build / 'project_description.json'
    flasher_path = build / 'flasher_args.json'
    description = json.loads(description_path.read_text())
    flasher = json.loads(flasher_path.read_text())
    if description.get('target') != 'esp32p4' or description.get('git_revision') != 'v5.5.3':
        raise RuntimeError('要求 ESP32-P4 / ESP-IDF v5.5.3 的实际构建产物')
    if description.get('project_version') != version:
        raise RuntimeError('构建版本与 version.txt 不一致')
    if Path(description['project_path']).resolve() != ROOT:
        raise RuntimeError('构建产物来自另一个工程目录')
    config = resolve_build_file(build, description['config_file'])
    sdkconfig = parse_config(config)
    if sdkconfig.get('CONFIG_BOARD_M5STACK_COREP4X') == 'y':
        raise RuntimeError('release.py 仅打包 Sila；CoreP4X 请使用独立构建目录中的 idf.py flash')
    if sdkconfig.get('CONFIG_SILA_BOARD_DIAGNOSTICS') == 'y':
        raise RuntimeError('硬件诊断构建不能作为普通固件发布；请切回默认关闭诊断的构建')
    cache = (build / 'CMakeCache.txt').read_text().splitlines()
    auth_flags = [line.partition('=')[2] for line in cache
                  if line.startswith('TAB5_SOFTWARE_AUTH:BOOL=')]
    if len(auth_flags) != 1 or auth_flags[0] not in ('ON', 'OFF'):
        raise RuntimeError('CMakeCache 缺少明确的 TAB5_SOFTWARE_AUTH:BOOL=ON/OFF')
    if (auth_flags[0] == 'ON') != (auth == 'local'):
        raise RuntimeError(f'请求的 --auth {auth} 与实际构建认证开关 {auth_flags[0]} 不一致')
    if int(description.get('min_rev', '0')) < 300:
        raise RuntimeError('产物仍针对 P4 v1.x，不能作为 Sila P4 v3.2 版本发布')

    segments = []
    for kind in ('bootloader', 'partition-table', 'app'):
        info = flasher[kind]
        offset = int(info['offset'], 0)
        path = resolve_build_file(build, info['file'])
        if flasher['flash_files'].get(info['offset']) != info['file']:
            raise RuntimeError(f'{kind} 与 flash_files 不一致')
        if info.get('encrypted', 'false') not in ('false', False):
            raise RuntimeError('此打包流程不支持加密产物')
        segments.append({'kind': kind, 'offset': offset, 'path': path})
    if len(flasher['flash_files']) != len(segments):
        raise RuntimeError('构建包含额外刷写文件，需要先核对是否覆盖原分区')
    if resolve_build_file(build, description['app_bin']) != segments[2]['path']:
        raise RuntimeError('project_description 与 flasher_args 的应用文件不一致')
    table = partitions(segments[1]['path'])
    if table.get('old_nvs', {}).get('offset') != 0x9000 or table['old_nvs']['size'] != 0x4000:
        raise RuntimeError('没有找到应保留的 old_nvs@0x9000/0x4000')
    if table.get('old_otadata', {}).get('offset') != 0xd000 or table['old_otadata']['size'] != 0x2000:
        raise RuntimeError('没有找到应保留的 old_otadata@0xd000/0x2000')
    if table.get('assets', {}).get('offset') != 0x820000 or table['assets']['size'] != 0x7e0000:
        raise RuntimeError('没有找到应保留的 assets@0x820000/0x7e0000')
    app_info = table.get('factory', {})
    if app_info.get('offset') != segments[2]['offset'] or app_info.get('offset') != 0x20000:
        raise RuntimeError('Sila 应用分区应位于 0x20000')
    if segments[2]['path'].stat().st_size > app_info['size']:
        raise RuntimeError('应用镜像超出 factory 分区')
    preserved = {name: table[name] for name in ('old_nvs', 'old_otadata', 'assets') if name in table}
    for image in segments:
        # esptool 按 4KiB 扇区擦除，检查擦除范围，不能只检查文件字节范围。
        start = image['offset'] & ~4095
        end = (image['offset'] + image['path'].stat().st_size + 4095) & ~4095
        for name, area in preserved.items():
            if start < area['offset'] + area['size'] and end > area['offset']:
                raise RuntimeError(f"{image['kind']} 的擦除范围会破坏 {name}")
    app_data = segments[2]['path'].read_bytes()
    if app_data[32:36] != bytes.fromhex('3254cdab') or app_data[48:80].split(b'\0')[0].decode() != version:
        raise RuntimeError('应用镜像中的版本描述不正确')
    for marker in (b'offline development baseline', b'Offline synthetic media', b'TEST_ONLY', b'USB_TEST'):
        if marker in app_data:
            raise RuntimeError('镜像残留测试标记：' + marker.decode())
    # 对 local 构建校验真实私钥字节，避免仅凭更新后的 CMakeCache 误标旧镜像。
    identity = ROOT / 'secrets/mfi/identity.pk8'
    identity_data = identity.read_bytes() if identity.is_file() else b''
    material_present = len(identity_data) >= 32 and identity_data in app_data
    if auth == 'local' and not material_present:
        raise RuntimeError('请求 local-auth，但应用镜像没有包含本地实验身份')
    if auth == 'none' and material_present:
        raise RuntimeError('请求 no-auth，但应用镜像仍包含实验私钥')
    if output.exists() and any(output.glob('*full*.bin')):
        raise RuntimeError('输出目录存在旧 full.bin；请移走后重试，不能与安全分段包混用')
    output.mkdir(parents=True, exist_ok=True)
    stem = f'carplay-sila-p4c5-v{version}-' + ('local-auth' if auth == 'local' else 'no-auth')
    images = []
    for segment in segments:
        dest = output / f"{stem}-{segment['kind']}.bin"
        shutil.copyfile(segment['path'], dest)
        images.append({'kind': segment['kind'], 'file': dest.name,
                       'flash_offset': hex(segment['offset']), 'bytes': dest.stat().st_size,
                       'sha256': sha(dest)})
    shutil.copyfile(config, output / 'sdkconfig')
    shutil.copyfile(flasher_path, output / 'build-flasher-args.json')
    # 该文件保留源构建目录元数据；刷写以 FLASH-INSTRUCTIONS 和 manifest 为准。
    shutil.copyfile(description_path, output / 'project-description.json')
    for name in ('LICENSE', 'THIRD_PARTY_NOTICES.md', 'dependencies.lock'):
        shutil.copyfile(ROOT / name, output / name)
    shutil.copytree(ROOT / 'licenses', output / 'licenses', dirs_exist_ok=True)
    csv_filename = sdkconfig.get('CONFIG_PARTITION_TABLE_CUSTOM_FILENAME', '').strip('"')
    csv_source = Path(csv_filename)
    if not csv_source.is_absolute():
        csv_source = ROOT / csv_source
    if csv_filename and csv_source.is_file():
        shutil.copyfile(csv_source, output / 'partitions-source.csv')
    (output / 'partitions-built.json').write_text(json.dumps(table, indent=2) + '\n')
    app = images[2]
    info = run(sys.executable, '-m', 'esptool', '--chip', 'esp32p4', 'image_info',
               str(output / app['file']), capture=True)
    (output / 'image-info.txt').write_text(info)
    flash_args = [str(arg) for arg in flasher['write_flash_args']]
    first_install = ['python3', '-m', 'esptool', '--chip', 'esp32p4', '-p', 'PORT', 'write_flash'] + flash_args
    for image in images:
        first_install.extend((image['flash_offset'], image['file']))
    app_upgrade = ['python3', '-m', 'esptool', '--chip', 'esp32p4', '-p', 'PORT', 'write_flash',
                   app['flash_offset'], app['file']]
    note = ('本地实验认证包：镜像含可提取的实验私钥，本任务不执行公开上传。\n'
            if auth == 'local' else '无认证身份包：可测试硬件，不能进入 CarPlay。\n')
    instructions = note + f'''
硬件：Sila P4C5 6.2 寸，ESP32-P4 v3.2，16MiB Flash，32MiB PSRAM。
SDK：ESP-IDF {description['git_revision']}。在当前包目录执行命令，将 PORT 换为实际串口。
先用 SHA256SUMS 校验文件；刷写前保存完整原固件备份。

首次安装（分别写 bootloader / partition table / app，保留分区之间的空洞）：
{shlex.join(first_install)}

以上三个文件的扇区擦除范围已检查，不覆盖 old_nvs@0x9000、old_otadata@0xd000、assets@0x820000。
首次安装将替换原固件的引导器、分区表和应用；原固件应用内容需要依靠完整备份恢复。

应用升级（仅限设备已经安装相同 Sila 分区布局）：
{shlex.join(app_upgrade)}

禁止将应用写到 0x0 / 0x10000；禁止合成为从 0x0 开始的填充 full.bin，填充会擦除保留分区。
不要擦除整片 Flash。不要把上述应用升级命令用于仍运行原小智分区布局的设备。

恢复完整原固件（仅使用此前从同一设备读取并验证过 SHA256 的 16MiB 原始备份，不是本包的文件）：
python3 -m esptool --chip esp32p4 -p PORT write_flash 0x0 /absolute/path/to/original-backup.bin
完整原始备份不随包交付，可能含个人配网信息；请保留在本地 backups/。
切换手机：拔线，在设备界面 Clear pairing，重启，再接入解锁的 iPhone 并确认信任。
'''
    (output / 'FLASH-INSTRUCTIONS.txt').write_text(instructions)
    source_status = run('git', 'status', '--porcelain', capture=True).strip()
    manifest = {
        'version': version, 'variant': 'local-auth' if auth == 'local' else 'no-auth',
        'software_auth': auth == 'local', 'auth_verified_by': 'CMakeCache TAB5_SOFTWARE_AUTH + binary identity presence',
        'public_upload_allowed': False, 'backup_included': False,
        'idf': description['git_revision'], 'target': description['target'],
        'min_chip_revision': description['min_rev'], 'max_chip_revision': description['max_rev'],
        'hardware': 'Sila P4C5 6.2in / ESP32-P4 v3.2 / 16MiB flash / 32MiB PSRAM / AXS15260D / ES8389',
        'upstream_repository': UPSTREAM_URL, 'upstream_revision': UPSTREAM_REV,
        'source_commit_at_packaging': run('git', 'rev-parse', 'HEAD', capture=True).strip(),
        'working_tree_dirty_at_packaging': bool(source_status),
        'source_status_at_packaging': source_status.splitlines(),
        'source_provenance_note': 'State captured at packaging; dirty source at original compile time is not reconstructable from ESP-IDF metadata.',
        'images': images, 'flash_settings': flasher['flash_settings'],
        'preserved_partitions': preserved,
        'sdkconfig_sha256': sha(config), 'dependencies_sha256_at_packaging': sha(ROOT / 'dependencies.lock'),
        'build_metadata_sha256': {'flasher_args.json': sha(flasher_path), 'project_description.json': sha(description_path)},
    }
    (output / 'manifest.json').write_text(json.dumps(manifest, indent=2, ensure_ascii=False) + '\n')
    files = sorted(p for p in output.rglob('*') if p.is_file() and p.name != 'SHA256SUMS')
    (output / 'SHA256SUMS').write_text(''.join(sha(p) + '  ' + p.relative_to(output).as_posix() + '\n' for p in files))
    print('Sila 分段固件包已生成：' + str(output))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--auth', choices=('local', 'none'), required=True,
                        help='local: 本地实验认证身份；none: 无认证硬件测试包')
    parser.add_argument('--build-dir', type=Path, help='构建目录，默认按认证变体分开')
    parser.add_argument('--package-only', action='store_true', help='仅打包已有产物，不重新构建；验证实际认证开关')
    args = parser.parse_args()
    version = (ROOT / 'version.txt').read_text().strip()
    if version != '1.0.0':
        parser.error('修改发布版本前请先复核 Sila 分区与恢复流程')
    variant = 'local-auth' if args.auth == 'local' else 'no-auth'
    build = args.build_dir or ROOT / ('build-release-sila-' + variant)
    if not build.is_absolute():
        build = ROOT / build
    build = build.resolve()
    output = ROOT / 'artifacts/releases/sila-p4c5' / ('v' + version) / variant
    if not args.package_only:
        if not os.environ.get('IDF_PATH') or run('idf.py', '--version', capture=True).strip() != 'ESP-IDF v5.5.3':
            parser.error('先 source ESP-IDF v5.5.3/export.sh；仅打包已有产物时无需激活 SDK')
        build.mkdir(parents=True, exist_ok=True)
        config = build / 'sdkconfig'
        # 使用独立发布配置，避免更改根目录正在使用的开发配置。
        if not config.exists():
            config.write_text('')
        run('idf.py', '-B', str(build), '-DIDF_TARGET=esp32p4',
            '-DSDKCONFIG=' + str(config), '-DSDKCONFIG_DEFAULTS=' + str(ROOT / 'sdkconfig.defaults'),
            '-DTAB5_SOFTWARE_AUTH=' + ('ON' if args.auth == 'local' else 'OFF'), 'build')
    package(build, output, args.auth, version)


if __name__ == '__main__':
    try:
        main()
    except (RuntimeError, KeyError, OSError, ValueError, subprocess.CalledProcessError) as error:
        sys.exit(f'固件打包失败：{error}')
