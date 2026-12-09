#!/usr/bin/env python3
"""Compile project adapter + vendor mocks, then cross-compile objects only."""
import argparse
import json
from pathlib import Path
import shlex
import subprocess
import tempfile

HERE = Path(__file__).resolve().parent
COMPONENT = HERE.parent
REPO = COMPONENT.parent.parent
parser = argparse.ArgumentParser()
parser.add_argument("--codec-dir", type=Path, required=True, help="Read-only official esp_audio_codec 2.6.2 package")
parser.add_argument("--idf-dir", type=Path, required=True)
parser.add_argument("--compile-commands", type=Path, default=REPO / "build/compile_commands.json")
args = parser.parse_args()
args.codec_dir = args.codec_dir.resolve()
args.idf_dir = args.idf_dir.resolve()
args.compile_commands = args.compile_commands.resolve()
manifest = (args.codec_dir / "idf_component.yml").read_text()
assert "version: 2.6.2" in manifest, "This adapter intentionally targets the pinned 2.6.2 public API"
vendor_includes = [args.codec_dir / sub for sub in ("include", "include/decoder", "include/decoder/impl", "include/encoder", "include/encoder/impl")]
includes = [COMPONENT / "include", REPO / "build/config", args.idf_dir / "components/esp_common/include", *vendor_includes]
with tempfile.TemporaryDirectory(prefix="corep4x-audio-tests-") as temp:
    binary = Path(temp) / "test_adapter"
    command = ["cc", "-std=c17", "-Wall", "-Wextra", "-Werror", "-g", "-fsanitize=address,undefined",
               *[f"-I{path}" for path in includes], str(COMPONENT / "corep4x_audio_codecs.c"),
               str(HERE / "test_adapter.c"), "-o", str(binary)]
    subprocess.run(command, check=True)
    subprocess.run([str(binary)], check=True)
    commands = json.loads(args.compile_commands.read_text())
    reference = next(item for item in commands if "/components/airplay_timing/" in item["file"])
    command = shlex.split(reference["command"])
    for source in ("corep4x_audio_codecs.c", "corep4x_audio_codecs_selftest.c"):
        cross = command.copy()
        cross[cross.index("-o") + 1] = str(Path(temp) / (source + ".obj"))
        cross[cross.index("-c") + 1] = str(COMPONENT / source)
        cross += [f"-I{path}" for path in includes] + ["-Werror", "-fstack-usage"]
        subprocess.run(cross, cwd=reference["directory"], check=True)
        print(f"PASS ESP32-P4 / IDF 5.5.3 object compile: {source}")
    for file in sorted(Path(temp).glob("*.su")):
        entries = [line for line in file.read_text().splitlines() if "selftest" in line or "fixture" in line]
        if entries:
            print("Adapter-only compiler stack usage (does not include vendor library):")
            print("\n".join(entries))
