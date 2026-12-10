#!/usr/bin/env python3
"""PCM endpoint fixture used by audio_link_test.cpp in place of hardware."""
import os
from pathlib import Path
import sys
import time

if sys.argv[1] == "list":
    print('{"virtual":true,"devices":[{"id":"31","kind":"microphone","name":"USB"}]}')
    sys.exit(0)

root = Path(os.environ["DK_AUDIO_TEST_DIR"])
(root / "started").touch()
if sys.argv[1] == "virtual-speaker":
    (root / "virtual-speaker.pid").write_text(str(os.getpid()))
print("DESKONNECT_READY", file=sys.stderr, flush=True)
if sys.argv[1] in ("microphone", "virtual-speaker"):
    burst = bool(os.getenv("DK_AUDIO_TEST_BURST"))
    # Four complete 5 ms blocks per capture notification.
    words = (960 if sys.argv[1] == "virtual-speaker" else 480) if burst else 512
    while True:
        sys.stdout.buffer.write(bytes.fromhex("00100008") * words)
        sys.stdout.buffer.flush()
        time.sleep(.02 if burst else .01)
else:
    with (root / "pcm").open("wb", buffering=0) as output:
        while data := sys.stdin.buffer.read(2048):
            if sys.argv[1] == "speaker" and (root / "fail-speaker").exists():
                (root / "fail-speaker").unlink()
                sys.exit(1)
            output.write(data)
            if sys.argv[1] == "speaker" and output.tell() == len(data):
                print("DK_PLAYED 480 0", file=sys.stderr, flush=True)
