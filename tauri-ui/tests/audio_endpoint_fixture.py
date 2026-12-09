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
print("DESKONNECT_READY", file=sys.stderr, flush=True)
if sys.argv[1] in ("microphone", "virtual-speaker"):
    while True:
        sys.stdout.buffer.write(bytes.fromhex("00100008") * 512)
        sys.stdout.buffer.flush()
        time.sleep(.01)
else:
    with (root / "pcm").open("wb", buffering=0) as output:
        while data := sys.stdin.buffer.read(2048):
            output.write(data)
