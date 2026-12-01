#!/usr/bin/env python3
"""Read a recoverable flash backup in bounded chunks; never write the device."""
import argparse
import hashlib
import json
from pathlib import Path
import subprocess
import sys


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--port', required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--size', type=lambda x: int(x, 0), default=0x1000000)
    parser.add_argument('--resume', action='store_true',
                        help='Resume partial chunks only from the same device without intervening flash changes')
    args = parser.parse_args()
    if args.output.exists():
        parser.error('Backup already exists; use a new output name to preserve the original')
    args.output.parent.mkdir(parents=True, exist_ok=True)
    chunk_dir = args.output.with_suffix('.chunks')
    if chunk_dir.exists() and any(chunk_dir.iterdir()) and not args.resume:
        parser.error('Partial chunks exist; use --resume only for the same unchanged device, or a new output name')
    chunk_dir.mkdir(exist_ok=True)
    chunk_size = 0x100000
    records = []
    for offset in range(0, args.size, chunk_size):
        size = min(chunk_size, args.size - offset)
        chunk = chunk_dir / f'{offset:08x}.bin'
        # Resume only chunks whose two independent reads previously matched.
        marker = chunk.with_suffix('.sha256')
        valid = (chunk.exists() and marker.exists() and chunk.stat().st_size == size
                 and hashlib.sha256(chunk.read_bytes()).hexdigest() == marker.read_text().strip())
        if not valid:
            for attempt in range(3):
                hashes = []
                for sample in range(2):
                    dest = chunk if sample == 0 else chunk.with_suffix('.verify.bin')
                    command = [sys.executable, '-m', 'esptool', '--port', args.port,
                               '--baud', '115200', 'read_flash', str(offset), str(size), str(dest)]
                    with (chunk_dir / f'{offset:08x}-{attempt}-{sample}.log').open('w') as log:
                        result = subprocess.run(command, stdout=log, stderr=subprocess.STDOUT)
                    if result.returncode or not dest.exists() or dest.stat().st_size != size:
                        break
                    hashes.append(hashlib.sha256(dest.read_bytes()).hexdigest())
                if len(hashes) == 2 and hashes[0] == hashes[1]:
                    marker.write_text(hashes[0] + '\n')
                    chunk.with_suffix('.verify.bin').unlink()
                    break
                print(f'Retrying chunk 0x{offset:08x}', flush=True)
            else:
                raise RuntimeError(f'Cannot verify backup chunk at 0x{offset:x}; device was not written')
        records.append({'offset': offset, 'size': size, 'sha256': marker.read_text().strip()})
        print(f'Verified 0x{offset:08x} ({offset + size}/{args.size} bytes)', flush=True)
    temporary = args.output.with_suffix('.partial')
    with temporary.open('wb') as output:
        for record in records:
            output.write((chunk_dir / f'{record["offset"]:08x}.bin').read_bytes())
    temporary.replace(args.output)
    digest = hashlib.sha256(args.output.read_bytes()).hexdigest()
    args.output.with_suffix('.json').write_text(json.dumps({
        'size': args.size, 'sha256': digest, 'port': args.port,
        'verification': 'two matching independent reads per chunk', 'chunks': records,
    }, indent=2) + '\n')
    print(f'Complete: {args.output} SHA256={digest}', flush=True)


if __name__ == '__main__':
    main()
