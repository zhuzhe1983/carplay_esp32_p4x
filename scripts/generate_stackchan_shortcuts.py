#!/usr/bin/env python3
"""Generate and Apple-sign the five local StackChan HTTP shortcuts on macOS."""
import argparse
import hashlib
import json
from pathlib import Path
import plistlib
import subprocess
import uuid

SCENES = {
    "idle": "机器人待机",
    "dance": "机器人跳舞",
    "night": "机器人小夜灯",
    "alert": "机器人预警",
    "stop": "机器人停止",
}
ENDPOINT = "http://stackchan.local/api/stackchan/mode"


def text_token(value):
    return {"WFSerializationType": "WFTextTokenString",
            "Value": {"string": value, "attachmentsByRange": {}}}


def workflow(mode, name):
    body = {"WFSerializationType": "WFDictionaryFieldValue", "Value": {
        "WFDictionaryFieldValueItems": [{"WFItemType": 0,
            "WFKey": text_token("mode"), "WFValue": text_token(mode)}]}}
    return {
        "WFWorkflowName": name,
        "WFWorkflowClientVersion": "4000", "WFWorkflowClientRelease": "26.0",
        "WFWorkflowMinimumClientVersion": 900,
        "WFWorkflowMinimumClientVersionString": "900",
        "WFWorkflowIcon": {"WFWorkflowIconStartColor": 4282601983,
                           "WFWorkflowIconGlyphNumber": 61440},
        "WFWorkflowImportQuestions": [], "WFWorkflowTypes": [],
        "WFWorkflowInputContentItemClasses": [],
        "WFWorkflowActions": [{
            "WFWorkflowActionIdentifier": "is.workflow.actions.downloadurl",
            "WFWorkflowActionParameters": {
                "UUID": str(uuid.uuid5(uuid.NAMESPACE_URL, ENDPOINT + "#" + mode)).upper(),
                "WFURL": ENDPOINT, "WFHTTPMethod": "POST",
                "WFHTTPBodyType": "JSON", "WFJSONValues": body,
            },
        }, {
            # Siri finishes without reading the HTTP response dictionary aloud.
            "WFWorkflowActionIdentifier": "is.workflow.actions.nothing",
            "WFWorkflowActionParameters": {},
        }],
    }


def main():
    root = Path(__file__).resolve().parent.parent
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output-dir", type=Path,
                        default=root / "board_components/corep4x_network/shortcuts")
    parser.add_argument("--unsigned-dir", type=Path,
                        default=root / "artifacts/stackchan-shortcuts")
    args = parser.parse_args()
    args.output_dir.mkdir(parents=True, exist_ok=True)
    args.unsigned_dir.mkdir(parents=True, exist_ok=True)
    manifest = []
    for mode, name in SCENES.items():
        filename = "stackchan_" + mode + ".shortcut"
        unsigned = args.unsigned_dir / filename
        signed = args.output_dir / filename
        unsigned.write_bytes(plistlib.dumps(workflow(mode, name), fmt=plistlib.FMT_BINARY))
        subprocess.run(["/usr/bin/shortcuts", "sign", "--mode", "anyone",
                        "--input", str(unsigned), "--output", str(signed)], check=True)
        data = signed.read_bytes()
        if not data.startswith(b"AEA1"):
            raise RuntimeError("Expected an Apple-signed shortcut: " + str(signed))
        manifest.append({"mode": mode, "name": name, "file": filename,
                         "endpoint": ENDPOINT, "sha256": hashlib.sha256(data).hexdigest(),
                         "unsigned_sha256": hashlib.sha256(unsigned.read_bytes()).hexdigest()})
        print("Signed", name, filename, len(data), "bytes", flush=True)
    (args.output_dir / "manifest.json").write_text(
        json.dumps(manifest, ensure_ascii=False, indent=2) + "\n")


if __name__ == "__main__":
    main()
