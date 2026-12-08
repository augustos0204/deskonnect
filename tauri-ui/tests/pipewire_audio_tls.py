"""Use the audio link harness (argv[1]) and temporary PEM (argv[2]) with real PipeWire."""
from contextlib import ExitStack
import array
import os
import select
import subprocess
import sys
import tempfile
import time

from pipewire_audio import ENDPOINT, nodes, until


def run(kind):
    mic = kind == "microphone"
    pattern = bytes.fromhex("00100008") * 64
    name = "deskonnect.virtual-" + kind
    assert name not in nodes()
    with ExitStack() as stack:
        def launch(args, **kwargs):
            proc = stack.enter_context(subprocess.Popen(args, **kwargs))
            stack.callback(proc.kill)
            return proc
        tone = stack.enter_context(tempfile.TemporaryFile())
        tone.write(pattern * 16000)
        tone.seek(0)
        # A distinct source/sink substitutes for the physical interface.
        raw = ["--raw"] if "--raw" in subprocess.check_output(["pw-cat", "--help"], text=True) else []
        physical = launch(["pw-cat", *raw, "--media-role=DeskonnectFixture", "--playback" if mic else "--record", "--rate=48000",
                           "--format=s16", "--channels=1" if mic else "--channels=2", "--target=0",
                           '--properties={"media.class":"Audio/%s","node.name":"test.hardware"}' % ("Source" if mic else "Sink"), "-"],
                          stdin=tone if mic else None, stdout=subprocess.DEVNULL if mic else subprocess.PIPE)
        props = until(lambda: nodes().get("test.hardware"))
        link = launch([sys.argv[1], sys.argv[2], str(ENDPOINT), kind, "live"], stdout=subprocess.PIPE,
                      env={**os.environ, "DK_AUDIO_PHYSICAL_SERIAL": str(props["object.serial"])})
        assert select.select([link.stdout], [], [], 7)[0] and link.stdout.readline() == b"active\n", kind
        serial = str(nodes()[name]["object.serial"])
        app = launch([ENDPOINT, kind, serial], stdin=None if mic else tone, stdout=subprocess.PIPE if mic else subprocess.DEVNULL,
                     stderr=subprocess.DEVNULL)
        reader = app.stdout if mic else physical.stdout
        data = bytearray()
        deadline = time.monotonic() + 4
        while pattern not in data and time.monotonic() < deadline:
            if select.select([reader], [], [], .2)[0]:
                data.extend(os.read(reader.fileno(), 8192))
        assert pattern in data, (kind, len(data), array.array("h", data[-32:]).tolist(), link.poll(), app.poll())
        link.terminate()
        link.wait(timeout=2)
        until(lambda: name not in nodes())


for role in ("microphone", "speaker"):
    run(role)
    print(role, "TLS / PipeWire OK")
