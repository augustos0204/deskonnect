#!/usr/bin/env python3
"""Synthetic stereo S16 at 48 kHz. Each 5 ms block embeds a shared-VM monotonic timestamp."""
import json
import os
from pathlib import Path
import struct
import sys
import time

folder = Path(os.environ["WORK"])
duration = int(os.environ["SECONDS_RUN"])
source = sys.argv[1] == "virtual-speaker"
print("DESKONNECT_READY", file=sys.stderr, flush=True)
stride = 960
tick = 5_000_000
deadline = time.monotonic_ns()
if source:
    for seq in range(duration * 200):
        time.sleep(max(0, (deadline - time.monotonic_ns()) / 1e9))
        os.write(1, struct.pack("!4sIQ", b"DKTS", seq, time.monotonic_ns()) + bytes(stride - 16))
        deadline += tick
    time.sleep(8)
else:
    os.set_blocking(0, False)
    buf = bytearray()
    rows = []
    empty = 0
    last = None
    with (folder / "observations").open("w", buffering=1) as log:
        while True:
            time.sleep(max(0, (deadline - time.monotonic_ns()) / 1e9))
            now = time.monotonic_ns()
            deadline = max(deadline + tick, now)
            try:
                # Consume only at the simulated sound-card rate.
                buf.extend(os.read(0, stride - len(buf)))
            except BlockingIOError:
                pass
            if len(buf) == stride:
                magic, seq, stamp = struct.unpack_from("!4sIQ", buf)
                assert magic == b"DKTS"
                if not rows:
                    deadline = now + tick
                delay = (now - stamp) / 1e6
                rows.append(delay)
                log.write(f"{seq} {delay:.3f} {now}\n")
                last = now
                buf.clear()
            elif rows:
                empty += 1
            if rows and (len(rows) >= duration * 200 or now - last > 2e9):
                (folder / "done").touch()
                time.sleep(2)
                break
