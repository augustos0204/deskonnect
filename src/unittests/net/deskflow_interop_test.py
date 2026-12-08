# SPDX-FileCopyrightText: (C) 2026 Deskonnect Developers
# SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception

"""Exercise both directions with real, separately installed core binaries on Linux/X11."""

import base64
import contextlib
import hashlib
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
def run(core, mode, profile, env, navigation=False, legacy_args=None):
    log = profile.with_suffix(".log")
    # Both endpoints simulate separate machines inside one IPC namespace.
    args = ["xvfb-run", "-a"]
    if navigation:
        # Capture only this fixture's DISPLAY and cookie. Never drive the host desktop.
        args.extend(["sh", "-c", 'printf "%s\\n" "$DISPLAY" "$XAUTHORITY" > "$1"; shift; exec "$@"',
                     "test-display", str(profile.with_suffix(".display"))])
    args.extend([str(core), *(legacy_args or [mode, "--new-instance", "--settings", str(profile)])])
    with log.open("w") as output:
        process = subprocess.Popen(args, stdout=output, stderr=subprocess.STDOUT, env=env, start_new_session=True)
        try:
            yield process, log
        finally:
            # Stop the core before Xvfb so Qt releases its single-instance lock.
            if process.poll() is None:
                with contextlib.suppress(OSError, subprocess.TimeoutExpired):
                    with socket.socket(socket.AF_UNIX) as control:
                        control.settimeout(2)
                        control.connect(str(Path(env["TMPDIR"]) / core.name))
                        control.sendall(b"stop\n")
                    process.wait(timeout=5)
            # Clean up any remaining processes in this test's display group.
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


def check_navigation(root, server_profile):
    display, cookie = server_profile.with_suffix(".display").read_text().splitlines()
    env = dict(os.environ, DISPLAY=display, XAUTHORITY=cookie)
    def key(*args):
        subprocess.run(["xdotool", *args], env=env, check=True, timeout=5)

    with socket.socket(socket.AF_UNIX) as control:
        control.settimeout(5)
        control.connect(str(root / "deskonnect-core"))
        with control.makefile("rb") as replies:
            def event(kind):
                for line in replies:
                    name, _, payload = line.strip().partition(b"=")
                    if name == kind:
                        return json.loads(base64.urlsafe_b64decode(payload + b"==="))
                raise AssertionError(f"Missing event {kind!r}")

            key("key", "ctrl+alt+Up")
            focus = event(b"deskFocus")
            assert focus["locked"] and focus["computer"] == "TestServer", focus
            numbers = focus["numbers"]
            key("mousemove", "1279", "500")
            key("key", "ctrl+alt+Right")
            focus = event(b"deskFocus")
            assert focus["computer"] == "TestClient" and focus["locked"], focus
            key("key", "ctrl+alt+Right")
            assert event(b"deskFocus")["computer"] == "TestServer"
            key("keydown", "Control_L", "keydown", "Super_L")
            state = event(b"screenSelector")
            assert state["visible"] and state["selected"] == "TestServer", state
            key("key", "Right")
            assert event(b"screenSelector")["selected"] == "TestClient"
            key("keyup", "Control_L", "keyup", "Super_L")
            assert not event(b"screenSelector")["visible"]
            assert event(b"deskFocus")["computer"] == "TestClient"
            key("key", "ctrl+alt+Right")
            assert event(b"deskFocus")["computer"] == "TestServer"
            key("keydown", "Control_L", "keydown", "Super_L")
            assert event(b"screenSelector")["visible"]
            key("key", "Right")
            assert event(b"screenSelector")["selected"] == "TestClient"
            key("key", "Escape")
            assert not event(b"screenSelector")["visible"]
            key("keyup", "Super_L", "keyup", "Control_L")
            key("keydown", "Control_L", "keydown", "Super_L")
            assert event(b"screenSelector")["selected"] == "TestServer"
            key("key", str(numbers["TestClient"]))
            assert not event(b"screenSelector")["visible"]
            assert event(b"deskFocus")["computer"] == "TestClient"
            key("keyup", "Super_L", "keyup", "Control_L")


def check_remote_selector(root, server_profile, client_dir):
    display, cookie = server_profile.with_suffix(".display").read_text().splitlines()
    env = dict(os.environ, DISPLAY=display, XAUTHORITY=cookie)
    def send(sock, name, value):
        encoded = base64.urlsafe_b64encode(json.dumps(value).encode()).rstrip(b"=")
        sock.sendall(name + b"=" + encoded + b"\n")

    def read(lines, kind):
        for line in lines:
            name, _, payload = line.strip().partition(b"=")
            if name == kind:
                return json.loads(base64.urlsafe_b64decode(payload + b"==="))
        raise AssertionError(f"Missing event {kind!r}")

    with socket.socket(socket.AF_UNIX) as server, socket.socket(socket.AF_UNIX) as client:
        server.settimeout(8)
        client.settimeout(8)
        server.connect(str(root / "deskonnect-core"))
        client.connect(str(client_dir / "deskonnect-core"))
        with server.makefile("rb") as local, client.makefile("rb") as remote:
            monitor = {"name":"Left","x":-1920,"y":0,"width":1920,"height":1080,"scale":1}
            send(server, b"layoutPublish", {"machineDetails":True})
            send(client, b"layoutIdentity", {"selector":True,"feedback":True,"feedbackVersion":2,"product":"deskonnect","monitor":monitor})
            details = read(local, b"layoutDetails")
            assert details["peer"] == "TestClient" and details["monitor"] == monitor, details
            subprocess.run(["xdotool","key","ctrl+alt+Right"], env=env, check=True)
            assert read(local, b"deskFocus")["computer"] == "TestClient"
            assert read(remote, b"screenFeedback") == {"kind":"switch","name":"TestClient","number":2}
            for locked in (True, False):
                subprocess.run(["xdotool","key","ctrl+alt+Up"], env=env, check=True)
                assert read(remote, b"screenFeedback") == {"kind":"lock","locked":locked}
                focus = read(local, b"deskFocus")
                assert focus["computer"] == "TestClient" and focus["locked"] == locked
            subprocess.run(["xdotool","keydown","Control_L","keydown","Super_L"], env=env, check=True)
            state = read(remote, b"screenSelector")
            assert state["visible"] and state["selected"] == "TestClient", state
            subprocess.run(["xdotool","key","Left","keyup","Super_L","keyup","Control_L"], env=env, check=True)
            assert read(remote, b"screenSelector")["selected"] == "TestServer"
            assert not read(remote, b"screenSelector")["visible"]
            assert read(local, b"deskFocus")["computer"] == "TestServer"
            # The live layout move above placed the peer below the server.
            width, height = map(int, subprocess.check_output(["xdotool","getdisplaygeometry"], env=env).split())
            subprocess.run(["xdotool","mousemove",str(width//2),str(height-8)], env=env, check=True)
            # XWarpPointer alone may not generate XI_RawMotion; use the virtual XTEST device.
            subprocess.run([sys.executable, "-c", """
import ctypes
x11 = ctypes.CDLL("libX11.so.6")
xtest = ctypes.CDLL("libXtst.so.6")
x11.XOpenDisplay.restype = ctypes.c_void_p
display = ctypes.c_void_p(x11.XOpenDisplay(None))
assert display and xtest.XTestFakeRelativeMotionEvent(display, 0, 20, 0)
x11.XSync(display, 0)
x11.XCloseDisplay(display)
"""], env=env, check=True)
            for stream, phase, edge in [(local, "out", "bottom"), (remote, "in", "top")]:
                ripple = read(stream, b"screenFeedback")
                assert (ripple["kind"], ripple["phase"], ripple["edge"]) == ("crossing", phase, edge), ripple
                assert abs(ripple["x"] - width//2) < 2, ripple


def check_received_input(server_profile, client_profile):
    def display_env(profile):
        display, cookie = profile.with_suffix(".display").read_text().splitlines()
        return dict(os.environ, DISPLAY=display, XAUTHORITY=cookie)

    source, destination = display_env(server_profile), display_env(client_profile)
    def drive(*args):
        subprocess.run(["xdotool", *args], env=source, check=True, timeout=3)

    deadline = time.monotonic() + 4
    while "entering computer" not in client_profile.with_suffix(".log").read_text() and time.monotonic() < deadline:
        time.sleep(.05)
    for down in (True, False):
        drive("keydown" if down else "keyup", "a")
        drive("mousedown" if down else "mouseup", "1")
        expected = b"down" if down else b"up"
        for _ in range(40):
            def received(device, item):
                result = subprocess.check_output(["xinput", "query-state", "Virtual core XTEST " + device], env=destination)
                return item + b"=" + expected in result
            if received("keyboard", b"key[38]") and received("pointer", b"button[1]"):
                break
            time.sleep(.05)
        else:
            raise AssertionError(f"Conventional client did not receive keyboard and mouse {expected!r}\n"
                                 + server_profile.with_suffix(".log").read_text()[-3000:]
                                 + client_profile.with_suffix(".log").read_text()[-2000:])


def tls_identity(directory, name):
    cert = directory / "cert.pem"
    key = directory / "key.pem"
    subprocess.run(["openssl", "req", "-x509", "-newkey", "rsa:2048", "-nodes", "-days", "1",
                    "-subj", f"/CN={name}", "-keyout", key, "-out", cert], check=True,
                   stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    der = subprocess.check_output(["openssl", "x509", "-in", cert, "-outform", "DER"])
    identity = directory / "identity.pem"
    identity.write_bytes(key.read_bytes() + cert.read_bytes())
    return identity, hashlib.sha256(der).hexdigest().upper()


def connect(server, client, protocol, tls=False, navigation=False, shared_input=False, wayland_check=None, receive_input=False):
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
        if server.name == "deskonnect-core":
            with layout.open("a") as output:
                output.write("section: options\n"
                             "  keystroke(Control+Alt+Right) = switchToNextScreen()\n"
                             "  keystroke(Control+Alt+Up) = lockCursorToScreen(toggle)\n"
                             "  keystroke(Control+Super) = chooseScreen()\nend\n")
        if receive_input:
            with layout.open("a") as output:
                output.write("section: options\n  connect(TestClient) = switchToScreen(TestClient)\nend\n")
        server_dir, client_dir = root / "server", root / "client"
        for directory in (server_dir, client_dir):
            (directory / "tls").mkdir(parents=True)
        security = f"[security]\ntlsEnabled={str(tls).lower()}\ncheckPeerFingerprints=true\n"
        server_settings = client_settings = f"port={port}\n[log]\nlevel=DEBUG\n" + security
        if tls:
            server_pem, server_fp = tls_identity(server_dir, "TestServer")
            client_pem, client_fp = tls_identity(client_dir, "TestClient")
            (client_dir / "tls/trusted-servers").write_text(f"v2:sha256:{server_fp}\n")
            (server_dir / "tls/trusted-clients").write_text(f"v2:sha256:{client_fp}\n")
            server_settings += f"certificate={server_pem}\n"
            client_settings += f"certificate={client_pem}\n"
        server_profile = server_dir / "server.ini"
        server_profile.write_text(
            f"[core]\ncomputerName=TestServer\ninterface=127.0.0.1\n{server_settings}"
            f"[computer_TestServer]\nname=TestServer\n[computer_TestClient]\nname=TestClient\n"
            f"[server]\nexternalConfig=true\nexternalConfigFile={layout}\nprotocol={protocol}\n"
        )
        client_profile = client_dir / "client.ini"
        client_profile.write_text(f"[core]\ncomputerName=TestClient\n{client_settings}[client]\nremoteHost=127.0.0.1\n")

        legacy = ["-f", "--name", "TestServer", "--address", f"127.0.0.1:{port}", "--config", str(layout)] if server.name == "synergys" else None
        with run(server, "server", server_profile, env, navigation or shared_input or wayland_check or receive_input, legacy) as (server_process, server_log):
            wait_for(server_process, server_log, "started server, waiting for clients")
            client_env = dict(env, TMPDIR=str(client_dir)) if server == client else env
            if wayland_check:
                client_env["XDG_SESSION_TYPE"] = "wayland"
            with run(client, "client", client_profile, client_env, shared_input or receive_input) as (client_process, client_log):
                wait_for(client_process, client_log, "connected to server")
                wait_for(server_process, server_log, 'client "TestClient" has connected')
                if tls:
                    wait_for(server_process, server_log, client_fp)
                    wait_for(client_process, client_log, server_fp)
                if server.name == "deskonnect-core":
                    check_live_move(root, layout, port)
                if wayland_check:
                    wayland_check(root, server_profile, client_profile)
                if receive_input:
                    check_received_input(server_profile, client_profile)
                if shared_input:
                    from shared_input_x11 import check_shared_input
                    check_shared_input(root, server_profile, client_profile)
                if navigation and server == client:
                    check_remote_selector(root, server_profile, client_dir)
                elif navigation:
                    check_navigation(root, server_profile)
        print(f"{client.name} -> {server.name} ({protocol}, TLS={tls})")


if __name__ == "__main__":
    assert shutil.which("xvfb-run"), "Install Xvfb and xauth on the test host"
    fork, upstream = (Path(arg).resolve(strict=True) for arg in sys.argv[1:3])
    if sys.argv[3:] == ["--receive-input"]:
        connect(upstream, fork, "synergy", receive_input=True)
        sys.exit(0)
    if sys.argv[3:] == ["--shared-input"]:
        connect(fork, fork, "synergy", tls=True, shared_input=True)
        sys.exit(0)
    if sys.argv[3:] == ["--navigation"]:
        assert shutil.which("xdotool"), "Install xdotool to drive the isolated Xvfb display"
        connect(fork, upstream, "synergy", navigation=True)
        connect(fork, fork, "synergy", navigation=True)
        sys.exit(0)
    assert fork.name == "deskonnect-core" and upstream.name == "deskflow-core"
    for family in ("barrier", "synergy"):
        for tls in (False, True):
            connect(upstream, fork, family, tls)
            connect(fork, upstream, family, tls)
