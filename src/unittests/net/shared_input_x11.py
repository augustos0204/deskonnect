# SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
"""Drive only the Xvfb devices created by deskflow_interop_test, including the slave devices."""
import base64
import ctypes as c
import json
import os
import socket
import subprocess
import time
import uuid
from contextlib import ExitStack


def check_shared_input(root, server_profile, client_profile):
    def environment(profile):
        display, auth = profile.with_suffix(".display").read_text().splitlines()
        return dict(os.environ, DISPLAY=display, XAUTHORITY=auth)

    def send(sock, name, value):
        wire = base64.urlsafe_b64encode(json.dumps(value).encode()).rstrip(b"=")
        sock.sendall(name + b"=" + wire + b"\n")

    def event(lines, kind, predicate=lambda _: True):
        for line in lines:
            name, _, wire = line.strip().partition(b"=")
            if name == kind:
                data = json.loads(base64.urlsafe_b64decode(wire + b"==="))
                if predicate(data):
                    return data
        raise AssertionError(f"Missing {kind!r}")

    server_env, client_env = environment(server_profile), environment(client_profile)
    with ExitStack() as stack:
        def channel(path):
            sock = stack.enter_context(socket.socket(socket.AF_UNIX))
            sock.settimeout(8)
            sock.connect(str(path / "deskonnect-core"))
            return sock, stack.enter_context(sock.makefile("rb"))

        server, local = channel(root)
        client, remote = channel(client_profile.parent)
        offer = str(uuid.uuid4())
        send(server, b"layoutPublish", {"machineDetails": True})
        send(client, b"layoutIdentity", {"inputOffer": offer})
        asked = event(local, b"inputOffer")
        assert (asked["offer"], asked["peer"]) == (offer, "TestClient")
        event(remote, b"remoteLayout", lambda m: m["inputSupported"] and not m["inputGranted"])

        # XTestFakeDevice* addresses the Xvfb physical slave, unlike xdotool's dedicated
        # XTEST slave. The server synthesizes into that distinct XTEST device.
        saved_auth = os.environ.get("XAUTHORITY")
        os.environ["XAUTHORITY"] = client_env["XAUTHORITY"]
        x11, xi, xt = [c.CDLL(n) for n in ("libX11.so.6", "libXi.so.6", "libXtst.so.6")]
        x11.XOpenDisplay.restype = c.c_void_p
        display = c.c_void_p(x11.XOpenDisplay(client_env["DISPLAY"].encode()))
        if saved_auth is None:
            del os.environ["XAUTHORITY"]
        else:
            os.environ["XAUTHORITY"] = saved_auth
        assert display
        devices = stack.enter_context(ExitStack())
        devices.callback(x11.XCloseDisplay, display)
        xi.XOpenDevice.restype = c.c_void_p

        def device(name):
            number = int(subprocess.check_output(["xinput", "list", "--id-only", name], env=client_env))
            dev = c.c_void_p(xi.XOpenDevice(display, number))
            assert dev
            devices.callback(xi.XCloseDevice, display, dev)
            return dev

        keyboard, mouse = device("Xvfb keyboard"), device("Xvfb mouse")
        def press(dev, button, down):
            fake = xt.XTestFakeDeviceKeyEvent if dev == keyboard else xt.XTestFakeDeviceButtonEvent
            assert fake(display, dev, button, int(down), None, 0, 0)
            x11.XSync(display, False)

        def state(name, token, expected, env=server_env):
            for _ in range(30):
                out = subprocess.check_output(["xinput", "query-state", name], env=env, text=True)
                if f"{token}={expected}" in out:
                    return
                time.sleep(.04)
            raise AssertionError(f"{name} {token} expected {expected}: {out}")

        def grant(enabled):
            send(server, b"layoutPublish", {"machineDetails": True,
                 "inputGrants": {asked["session"]: offer} if enabled else {}})
            event(remote, b"remoteLayout", lambda m: bool(m["inputGranted"]) == enabled)

        press(keyboard, 38, True)
        state("Virtual core XTEST keyboard", "key[38]", "up")
        press(keyboard, 38, False)
        grant(True)
        press(keyboard, 38, True)
        state("Virtual core XTEST keyboard", "key[38]", "down")
        press(mouse, 1, True)
        state("Virtual core XTEST pointer", "button[1]", "down")
        def select_devices(selected, local_devices=3):
            send(server, b"layoutPublish", {"machineDetails": True, "inputGrants": {asked["session"]: offer},
                 "inputMasks": {asked["session"]: selected}, "localDevices": local_devices})
            event(remote, b"remoteLayout", lambda m: m["inputGranted"] == offer and m["activeDevices"] == selected)

        select_devices(2)
        state("Virtual core XTEST pointer", "button[1]", "up")
        state("Virtual core XTEST keyboard", "key[38]", "down")
        select_devices(0)
        state("Virtual core XTEST keyboard", "key[38]", "up")
        press(keyboard, 38, False)
        press(mouse, 1, False)
        select_devices(1)
        press(keyboard, 38, True)
        press(mouse, 1, True)
        state("Virtual core XTEST keyboard", "key[38]", "up")
        state("Virtual core XTEST pointer", "button[1]", "down")
        grant(False)
        state("Virtual core XTEST keyboard", "key[38]", "up")
        state("Virtual core XTEST pointer", "button[1]", "up")
        press(keyboard, 38, False)
        press(mouse, 1, False)

        grant(True)
        def point(env):
            fields = subprocess.check_output(["xdotool", "getmouselocation", "--shell"], env=env, text=True)
            coords = dict(line.split("=") for line in fields.splitlines())
            return int(coords["X"]), int(coords["Y"])

        before = point(server_env)
        axes = (c.c_int * 2)(12, 4)
        assert xt.XTestFakeDeviceMotionEvent(display, mouse, True, 0, axes, 2, 0)
        x11.XSync(display, False)
        time.sleep(.05)
        assert xt.XTestFakeDeviceMotionEvent(display, mouse, True, 0, axes, 2, 0)
        x11.XSync(display, False)
        for _ in range(30):
            if point(server_env) != before: break
            time.sleep(.04)
        else: raise AssertionError("Client mouse did not move the server cursor")

        subprocess.run(["xdotool", "key", "ctrl+alt+Right"], env=server_env, check=True)
        event(local, b"deskFocus", lambda m: m["computer"] == "TestClient")
        # Pausing the server keyboard releases it on the focused client while
        # the independently approved client mouse still reaches that target.
        subprocess.run(["xdotool", "keydown", "a"], env=server_env, check=True)
        state("Virtual core XTEST keyboard", "key[38]", "down", client_env)
        send(server, b"layoutPublish", {"machineDetails": True, "inputGrants": {asked["session"]: offer},
                                       "localDevices": 1})
        state("Virtual core XTEST keyboard", "key[38]", "up", client_env)
        press(mouse, 1, True)
        state("Virtual core XTEST pointer", "button[1]", "down", client_env)
        press(mouse, 1, False)
        subprocess.run(["xdotool", "keyup", "a"], env=server_env, check=True)
        subprocess.run(["xdotool", "mousedown", "1"], env=server_env, check=True)
        state("Virtual core XTEST pointer", "button[1]", "down", client_env)
        send(server, b"layoutPublish", {"machineDetails": True, "inputGrants": {asked["session"]: offer},
                                       "localDevices": 2})
        state("Virtual core XTEST pointer", "button[1]", "up", client_env)
        subprocess.run(["xdotool", "keydown", "a"], env=server_env, check=True)
        state("Virtual core XTEST keyboard", "key[38]", "down", client_env)
        subprocess.run(["xdotool", "keyup", "a", "mouseup", "1"], env=server_env, check=True)
        send(server, b"layoutPublish", {"machineDetails": True, "inputGrants": {asked["session"]: offer},
                                       "localDevices": 3})
        # The client is now both source and destination. Its own injected events
        # must pass through to local applications exactly once.
        press(keyboard, 50, True)  # Shift_L
        state("Virtual core XTEST keyboard", "key[50]", "down", client_env)
        subprocess.run(["xdotool", "keydown", "Shift_L"], env=server_env, check=True)
        time.sleep(.1)
        press(keyboard, 50, False)
        state("Virtual core XTEST keyboard", "key[50]", "down", client_env)
        subprocess.run(["xdotool", "keyup", "Shift_L"], env=server_env, check=True)
        state("Virtual core XTEST keyboard", "key[50]", "up", client_env)
        press(mouse, 1, True)
        state("Virtual core XTEST pointer", "button[1]", "down", client_env)
        grant(False)
        state("Virtual core XTEST pointer", "button[1]", "up", client_env)
        press(mouse, 1, False)

        subprocess.run(["xdotool", "key", "ctrl+alt+Right"], env=server_env, check=True)
        event(local, b"deskFocus", lambda m: m["computer"] == "TestServer")
        grant(True)
        press(mouse, 1, True)
        state("Virtual core XTEST pointer", "button[1]", "down")
        devices.close()
        client.sendall(b"stop\n")
        state("Virtual core XTEST pointer", "button[1]", "up")
