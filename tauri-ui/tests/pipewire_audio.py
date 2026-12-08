"""Run inside an isolated PipeWire + WirePlumber session with pw-cat and pw-dump."""
import array
import contextlib
import json
import os
from pathlib import Path
import select
import subprocess
import tempfile
import time
import unittest

ENDPOINT = Path(__file__).resolve().parents[1] / "native/audio/pipewire-endpoint"


def nodes():
    graph = json.loads(subprocess.check_output(["pw-dump"], timeout=3))
    return {p["node.name"]: p for item in graph
            if item["type"] == "PipeWire:Interface:Node"
            and (p := item["info"]["props"]).get("node.name")}


def until(probe):
    deadline = time.monotonic() + 5
    while time.monotonic() < deadline:
        result = probe()
        if result:
            return result
        time.sleep(.05)
    raise AssertionError("PipeWire did not reach the expected state")


@contextlib.contextmanager
def endpoint(*args, **kwargs):
    with subprocess.Popen([ENDPOINT, *args], **{"stderr":subprocess.DEVNULL, **kwargs}) as child:
        try:
            yield child
        finally:
            child.kill()


class AudioTest(unittest.TestCase):
    def check_route(self, virtual, physical, device_class):
        name = "deskonnect." + virtual
        self.assertNotIn(name, nodes(), "test requires an unused Deskonnect endpoint")
        with tempfile.TemporaryFile() as tone:
            # Two exact levels, at a period short enough to fit in any read.
            pattern = array.array("h", [0, 4000, 0, -4000, 0, 2000, 0, -2000]).tobytes()
            tone.write(pattern * 200000)
            tone.seek(0)
            virtual_args = {"stdin": tone} if virtual == "virtual-microphone" else {"stdout": subprocess.PIPE}
            with endpoint(virtual, **virtual_args) as device:
                props = until(lambda: nodes().get(name))
                self.assertEqual(props["media.class"], device_class)
                serial = str(props["object.serial"])
                physical_args = {"stdin": tone} if physical == "speaker" else {"stdout": subprocess.PIPE}
                with endpoint(physical, serial, **physical_args) as app:
                    reader = device.stdout or app.stdout
                    received = bytearray()
                    deadline = time.monotonic() + 5
                    while pattern * 4 not in received and time.monotonic() < deadline:
                        if select.select([reader], [], [], .2)[0]:
                            data = os.read(reader.fileno(), 8192)
                            if not data:
                                break
                            received.extend(data)
                    self.assertTrue(pattern * 4 in received, "expected both PCM levels at unity gain")
        until(lambda: name not in nodes())

    def test_speaker(self):
        self.check_route("virtual-speaker", "speaker", "Audio/Sink")

    def test_microphone(self):
        self.check_route("virtual-microphone", "microphone", "Audio/Source")

    def test_application_volume_and_mute(self):
        with tempfile.TemporaryFile() as tone:
            tone.write(array.array("h", [4000, -4000] * 2048).tobytes() * 500)
            tone.seek(0)
            with endpoint("virtual-speaker", stdout=subprocess.PIPE, stderr=subprocess.DEVNULL) as sink:
                props = until(lambda: nodes().get("deskonnect.virtual-speaker"))
                args = ["pw-cat", "--playback", "--media-role=DeskonnectVolumeTest", "--rate=48000", "--format=s16", "--channels=2",
                        "--target=" + str(props["object.serial"]), '--properties={"node.name":"test.app-volume"}', "-"]
                if "--raw" in subprocess.check_output(["pw-cat", "--help"], text=True):
                    args.insert(1, "--raw")
                with subprocess.Popen(args, stdin=tone) as player:
                    try:
                        until(lambda: nodes().get("test.app-volume"))
                        graph = json.loads(subprocess.check_output(["pw-dump"]))
                        node = next(n["id"] for n in graph if n.get("info", {}).get("props", {}).get("node.name") == "test.app-volume")
                        for settings, expected in [("{ mute: false, channelVolumes: [ 1.0 1.0 ] }", 4000),
                                                   ("{ channelVolumes: [ 0.5 0.5 ] }", 2000), ("{ mute: true }", 0)]:
                            subprocess.run(["pw-cli", "set-param", str(node), "Props", settings],
                                           check=True, stdout=subprocess.DEVNULL)
                            def reached_level():
                                if not select.select([sink.stdout], [], [], .1)[0]:
                                    return False
                                block = array.array("h", os.read(sink.stdout.fileno(), 4096))
                                return bool(block) and max(map(abs, block)) == expected
                            until(reached_level)
                    finally:
                        player.kill()

    def test_requires_explicit_physical_device(self):
        for value in ("auto", "0", "-1", ""):
            self.assertEqual(subprocess.run([ENDPOINT, "microphone", value]).returncode, 64)


if __name__ == "__main__":
    unittest.main()
