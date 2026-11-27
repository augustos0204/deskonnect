# SPDX-FileCopyrightText: (C) 2026 Deskonnect Developers
# SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception

"""Exercise both directions with real, separately installed core binaries on Linux/X11."""

import contextlib
import os
from pathlib import Path
import shutil
import signal
import socket
import subprocess
import sys
import tempfile
import time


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
            f"[server]\nexternalConfig=true\nexternalConfigFile={layout}\nprotocol={protocol}\n"
        )
        client_profile = root / "client.ini"
        client_profile.write_text(f"[core]\ncomputerName=TestClient\n{settings}[client]\nremoteHost=127.0.0.1\n")

        with run(server, "server", server_profile, env) as (server_process, server_log):
            wait_for(server_process, server_log, "started server, waiting for clients")
            with run(client, "client", client_profile, env) as (client_process, client_log):
                wait_for(client_process, client_log, "connected to server")
                wait_for(server_process, server_log, 'client "TestClient" has connected')
        print(f"{client.name} -> {server.name} ({protocol})")


if __name__ == "__main__":
    assert shutil.which("xvfb-run"), "Install Xvfb and xauth on the test host"
    fork, upstream = (Path(arg).resolve(strict=True) for arg in sys.argv[1:])
    assert fork.name == "deskonnect-core" and upstream.name == "deskflow-core"
    for family in ("barrier", "synergy"):
        connect(upstream, fork, family)
        connect(fork, upstream, family)
