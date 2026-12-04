# SPDX-FileCopyrightText: (C) 2026 Deskonnect Developers
# SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception

"""Exercise both directions with real, separately installed core binaries on Linux/X11."""

import base64
import contextlib
import json
import os
from pathlib import Path
import shutil
import signal
import socket
import subprocess
import sys
import tempfile
import time
import uuid


def wait_for(process, log, message):
    deadline = time.monotonic() + 15
    while time.monotonic() < deadline:
        output = log.read_text(errors="replace")
        if message in output:
            return
        if process.poll() is not None:
            break
        time.sleep(0.1)
    raise RuntimeError(f"Expected {message!r} in {log.name}:\n{output}")


@contextlib.contextmanager
def run(core, mode, profile, env):
    log = profile.with_suffix(".log")
    args = ["xvfb-run", "-a", str(core), mode, "--settings", str(profile)]
    with log.open("w") as output:
        process = subprocess.Popen(args, stdout=output, stderr=subprocess.STDOUT, env=env, start_new_session=True)
        try:
            yield process, log
        finally:
            # xvfb-run, Xvfb and the core belong to the test's process group.
            with contextlib.suppress(ProcessLookupError):
                os.killpg(process.pid, signal.SIGTERM)
            try:
                process.wait(timeout=5)
            except subprocess.TimeoutExpired:
                os.killpg(process.pid, signal.SIGKILL)
                process.wait(timeout=5)


def established_connection(port):
    for table in ("/proc/net/tcp", "/proc/net/tcp6"):
        for line in Path(table).read_text().splitlines()[1:]:
            fields = line.split()
            if int(fields[1].split(":")[1], 16) == port and fields[3] == "01":
                return fields[9]  # Kernel inode of the established server socket.
    raise AssertionError("Expected the original client connection to remain established")


def check_live_move(root, layout, port):
    connection = established_connection(port)
    request = str(uuid.uuid4())
    with socket.socket(socket.AF_UNIX) as control:
        control.settimeout(5)
        control.connect(str(root / "deskonnect-core"))
        layout.write_text(layout.read_text().replace("right =", "down =").replace("left =", "up ="))
        control.sendall(f"layoutReload={request}\n".encode())
        with control.makefile("rb") as replies:
            for line in replies:
                if line.startswith(b"layoutReloaded="):
                    encoded = line.partition(b"=")[2].strip()
                    result = json.loads(base64.urlsafe_b64decode(encoded + b"==="))
                    assert result == {"id": request, "applied": True}, result
                    break
            else:
                raise AssertionError("The server closed before confirming the move")
    assert established_connection(port) == connection, "The server replaced the client's TCP connection"


def connect(server, client, protocol):
    with tempfile.TemporaryDirectory(prefix="deskonnect-interop-") as directory:
        root = Path(directory)
        env = dict(os.environ, XDG_CONFIG_HOME=directory, XDG_STATE_HOME=directory, TMPDIR=directory,
                   QT_QPA_PLATFORM="xcb", XDG_SESSION_TYPE="x11")
        env.pop("WAYLAND_DISPLAY", None)
        with socket.socket() as listener:
            listener.bind(("127.0.0.1", 0))
            port = listener.getsockname()[1]

        layout = root / "layout.conf"
        layout.write_text(
            "section: screens\n  TestServer:\n  TestClient:\nend\n"
            "section: links\n  TestServer:\n    right = TestClient\n"
            "  TestClient:\n    left = TestServer\nend\n"
        )
        settings = f"port={port}\n[security]\ntlsEnabled=false\n[log]\nlevel=DEBUG\n"
        server_profile = root / "server.ini"
        server_profile.write_text(
            f"[core]\ncomputerName=TestServer\ninterface=127.0.0.1\n{settings}"
            f"[computer_TestServer]\nname=TestServer\n[computer_TestClient]\nname=TestClient\n"
            f"[server]\nexternalConfig=true\nexternalConfigFile={layout}\nprotocol={protocol}\n"
        )
        client_profile = root / "client.ini"
        client_profile.write_text(f"[core]\ncomputerName=TestClient\n{settings}[client]\nremoteHost=127.0.0.1\n")

        with run(server, "server", server_profile, env) as (server_process, server_log):
            wait_for(server_process, server_log, "started server, waiting for clients")
            with run(client, "client", client_profile, env) as (client_process, client_log):
                wait_for(client_process, client_log, "connected to server")
                wait_for(server_process, server_log, 'client "TestClient" has connected')
                if server.name == "deskonnect-core":
                    check_live_move(root, layout, port)
        print(f"{client.name} -> {server.name} ({protocol})")


if __name__ == "__main__":
    assert shutil.which("xvfb-run"), "Install Xvfb and xauth on the test host"
    fork, upstream = (Path(arg).resolve(strict=True) for arg in sys.argv[1:])
    assert fork.name == "deskonnect-core" and upstream.name == "deskflow-core"
    for family in ("barrier", "synergy"):
        connect(upstream, fork, family)
        connect(fork, upstream, family)
