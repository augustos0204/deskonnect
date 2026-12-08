"""Post-install virtual endpoint smoke. Run on an idle Deskonnect installation."""
import argparse
from contextlib import ExitStack
import json
from pathlib import Path
import subprocess
import sys
import time

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("helper", type=Path, help="installed deskonnect-audio-endpoint executable")
args = parser.parse_args()
helper = args.helper.resolve(strict=True)


def devices():
    if sys.platform.startswith("linux"):
        graph = json.loads(subprocess.check_output(["pw-dump"], timeout=4))
        names = [item.get("info", {}).get("props", {}).get("node.name") for item in graph]
        return {k for k in ("microphone", "speaker") if "deskonnect.virtual-" + k in names}
    found = json.loads(subprocess.check_output([helper, "inspect"], timeout=5))
    if not found["virtual"]:
        raise RuntimeError("Install the Deskonnect virtual audio component before this test")
    return {d["kind"] for d in found["devices"] if d["virtual"]}


def expect(expected):
    deadline = time.monotonic() + 8
    while time.monotonic() < deadline:
        actual = devices()
        if actual == expected:
            return
        time.sleep(.2)
    raise RuntimeError(f"Expected {expected}, found {actual}")


if devices():
    raise RuntimeError("End existing audio routes before testing")
with ExitStack() as stack:
    children = {}
    for kind in ("microphone", "speaker"):
        proc = stack.enter_context(subprocess.Popen([helper, "virtual-" + kind], stdin=subprocess.PIPE,
                                                    stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL))
        stack.callback(proc.kill)
        children[kind] = proc
        expect(set(children))
    for kind in ("speaker", "microphone"):
        child = children.pop(kind)
        child.terminate()
        child.wait(timeout=5)
        expect(set(children))
print("Virtual devices appeared and disappeared independently.")
