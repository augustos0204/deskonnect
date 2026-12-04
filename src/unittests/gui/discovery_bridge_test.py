# SPDX-FileCopyrightText: (C) 2026 Deskflow Developers
# SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception

"""Exercise the real Tauri controller wire protocol without starting input capture."""

import json
import os
from pathlib import Path
import socket
import subprocess
import sys
import tempfile

with tempfile.TemporaryDirectory() as directory:
    root = Path(directory)
    settings = root / "Deskonnect"
    settings.mkdir()
    (settings / "Deskonnect.conf").write_text(
        "[core]\ncomputerName=bridge-test\nport=25302\ncoreMode=2\n"
        r"[internalConfig]" "\n" r"screens\size=2" "\n" r"screens\1\name=Atlas" "\n" r"screens\2\name=bridge-test" "\n"
        "[security]\ntlsEnabled=false\n[gui]\nstartCoreWithGui=false\n"
    )
    env = {**os.environ, "XDG_CONFIG_HOME": directory, "XDG_STATE_HOME": directory,
           "XDG_RUNTIME_DIR": directory, "QT_QPA_PLATFORM": "offscreen", "TMPDIR": directory}
    upstream = root / "Deskflow" / "Deskflow.conf"
    upstream.parent.mkdir()
    upstream_settings = "[core]\ncomputerName=upstream-test\nport=24800\n"
    upstream.write_text(upstream_settings)

    # Simulate the upstream GUI listening on the old IPC name.
    with socket.socket(socket.AF_UNIX) as upstream_ipc:
        upstream_socket = root / "deskflow-gui"
        upstream_ipc.bind(str(upstream_socket))
        upstream_ipc.listen()
        requests = [{"action": "snapshot"}, {"action": "start", "mode": "client", "host": "", "port": 0}]
        result = subprocess.run([sys.argv[1], "--tauri-bridge"], capture_output=True, text=True, env=env,
                                input="".join(json.dumps(request) + "\n" for request in requests), timeout=10)
        assert upstream_socket.is_socket(), "Deskonnect removed the upstream GUI socket"
        assert upstream.read_text() == upstream_settings, "Deskonnect wrote to the upstream profile"
    if result.returncode:
        raise RuntimeError(result.stderr)
    events = [json.loads(line) for line in result.stdout.splitlines()]
    states = [item["value"] for item in events if item["type"] == "state"]
    assert any(s["process"] == "Stopped" and s["name"] == "bridge-test" and s["port"] == 25302
               for s in states), events
    assert any(s.get("screens") == [
        {"name": "Atlas", "column": 0, "row": 0, "local": False},
        {"name": "bridge-test", "column": 1, "row": 0, "local": True},
    ] for s in states), states
    assert any(item["type"] == "error" for item in events), events

    # Apply a server-side drop, reject a stale concurrent write, and reopen the saved geometry.
    with subprocess.Popen([sys.argv[1], "--tauri-bridge"], stdin=subprocess.PIPE,
                          stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, env=env) as bridge:
        try:
            def read_event(kind):
                for line in bridge.stdout:
                    event = json.loads(line)
                    if event["type"] == kind:
                        return event["value"]
                raise AssertionError("bridge closed")

            def send(command):
                bridge.stdin.write(json.dumps(command) + "\n")
                bridge.stdin.flush()

            state = read_event("state")
            machine = state["machines"][state["name"]]
            assert machine["hostname"] and machine["os"] in ("windows", "macos", "linux", "freebsd", "unknown")
            assert not state["shareUser"] and not machine["user"]
            send({"action": "shareUser", "enabled": True})
            shared = read_event("state")
            assert shared["shareUser"] and shared["machines"][state["name"]]["user"] == shared["localUser"]
            send({"action": "shareUser", "enabled": False})
            private = read_event("state")
            assert not private["machines"][state["name"]]["user"]
            assert private["revision"] == state["revision"]
            move = dict(action="moveScreen", source="Atlas", anchor="bridge-test", side="down", revision=state["revision"])
            send(move)
            changed = read_event("state")
            assert changed["revision"] != state["revision"]
            host, client = changed["screens"]
            assert client["name"] == "Atlas" and client["row"] == host["row"] + 1 and client["column"] == host["column"]
            send(move)
            assert "mudou" in read_event("error")
            send({"action": "quit"})
            assert bridge.wait(timeout=6) == 0
        finally:
            if bridge.poll() is None:
                bridge.kill()

    # Reopening the editor focuses it, and the bridge still serves state and quit while it is modal.
    with subprocess.Popen([sys.argv[1], "--tauri-bridge"], stdin=subprocess.PIPE,
                          stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, env=env) as bridge:
        try:
            for action in ["topology", "topology", "snapshot", "quit"]:
                bridge.stdin.write(json.dumps({"action": action}) + "\n")
            bridge.stdin.flush()
            assert bridge.wait(timeout=6) == 0
            events = [json.loads(line) for line in bridge.stdout]
            assert not any(event["type"] == "error" for event in events), events
            assert any(e["type"] == "state" and e["value"]["screens"] == changed["screens"] for e in events)
            assert sum(event["type"] == "state" for event in events) >= 2, events
            assert {"type": "window", "value": "quit"} in events
        finally:
            if bridge.poll() is None:
                bridge.kill()
