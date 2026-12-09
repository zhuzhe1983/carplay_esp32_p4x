"""Validate packaged Siri scene names, HTTP contract and signed download assets."""
import hashlib
import importlib.util
import json
from pathlib import Path
import plistlib

root = Path(__file__).resolve().parent.parent
spec = importlib.util.spec_from_file_location("shortcut_generator", root / "scripts/generate_stackchan_shortcuts.py")
generator = importlib.util.module_from_spec(spec)
spec.loader.exec_module(generator)
assets = root / "board_components/corep4x_network/shortcuts"
manifest = json.loads((assets / "manifest.json").read_text())
expected = {"idle": "机器人待机", "dance": "机器人跳舞", "night": "机器人小夜灯",
            "alert": "机器人预警", "stop": "机器人停止"}
assert len(manifest) == len(expected)
assert {entry["mode"]: entry["name"] for entry in manifest} == expected
page = (root / "board_components/corep4x_network/web/corep4x_controls.html").read_text()
for entry in manifest:
    mode, name = entry["mode"], entry["name"]
    workflow = generator.workflow(mode, name)
    assert workflow["WFWorkflowName"] == name
    assert len(workflow["WFWorkflowActions"]) == 2
    action = workflow["WFWorkflowActions"][0]
    assert action["WFWorkflowActionIdentifier"] == "is.workflow.actions.downloadurl"
    parameters = action["WFWorkflowActionParameters"]
    assert parameters["WFURL"] == "http://stackchan.local/api/stackchan/mode"
    assert parameters["WFHTTPMethod"] == "POST" and parameters["WFHTTPBodyType"] == "JSON"
    fields = parameters["WFJSONValues"]["Value"]["WFDictionaryFieldValueItems"]
    assert len(fields) == 1
    assert fields[0]["WFKey"]["Value"]["string"] == "mode"
    assert fields[0]["WFValue"]["Value"]["string"] == mode
    unsigned = plistlib.dumps(workflow, fmt=plistlib.FMT_BINARY)
    assert hashlib.sha256(unsigned).hexdigest() == entry["unsigned_sha256"], "Regenerate signed assets after workflow changes"
    data = (assets / entry["file"]).read_bytes()
    assert data.startswith(b"AEA1") and hashlib.sha256(data).hexdigest() == entry["sha256"]
    assert "/shortcuts/" + entry["file"] in page and "嘿 Siri，" + name in page
print("StackChan Siri: five signed assets, Chinese names, POST/JSON scene mapping, mDNS port-80 address and page links passed")
