# SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
"""Run under dbus-run-session. Uses a private portal and a real libeis socket."""
import base64
import json
import uuid
from concurrent.futures import ThreadPoolExecutor
from deskflow_interop_test import connect
import os
import select
from pathlib import Path
import socket
import struct
import subprocess
import sys
import tempfile
import time

import dbus
import dbus.service
from dbus.mainloop.glib import DBusGMainLoop
from gi.repository import GLib

ROOT = "/org/freedesktop/portal/desktop"
CAPTURE = "org.freedesktop.portal.InputCapture"
REQUEST = "org.freedesktop.portal.Request"
SESSION = ROOT + "/session/test/client"


class Portal(dbus.service.Object):
    def __init__(self, bus, path):
        super().__init__(bus, ROOT)
        self.bus = bus
        self.path = path
        self.allowed = False
        self.enabled = False
        self.requests = 0
        self.capabilities = 0

    def reply(self, sender, opts, values, code=0):
        path = ROOT + "/request/" + sender[1:].replace(".", "_") + "/" + opts["handle_token"]
        response = dbus.lowlevel.SignalMessage(path, REQUEST, "Response")
        response.set_destination(sender)
        response.append(code, values, signature="ua{sv}")

        def send():
            self.bus.send_message(response)
            return False

        GLib.idle_add(send)
        return dbus.ObjectPath(path)

    @dbus.service.method("org.freedesktop.DBus.Properties", in_signature="ss", out_signature="v")
    def Get(self, interface, prop):
        if prop == "SupportedCapabilities" or prop == "AvailableDeviceTypes":
            return dbus.UInt32(3)
        if prop == "version" and interface in (CAPTURE, REMOTE, "org.freedesktop.portal.ScreenCast"):
            return dbus.UInt32(2 if interface.endswith("RemoteDesktop") else 1)
        raise dbus.exceptions.DBusException("Unknown property")

    @dbus.service.method(CAPTURE, in_signature="sa{sv}", out_signature="o", sender_keyword="sender")
    def CreateSession(self, parent, opts, sender):
        self.requests += 1
        self.capabilities = int(opts["capabilities"])
        assert self.capabilities in (1, 2, 3)
        values = {"session_handle": dbus.ObjectPath(SESSION), "capabilities": dbus.UInt32(self.capabilities)}
        return self.reply(sender, opts, values, 0 if self.allowed else 1)

    @dbus.service.method(CAPTURE, in_signature="oa{sv}", out_signature="o", sender_keyword="sender")
    def GetZones(self, session, opts, sender):
        return self.reply(sender, opts, {"zones": dbus.Array([(800, 600, 0, 0)], signature="(uuii)"),
                                         "zone_set": dbus.UInt32(1)})

    @dbus.service.method(CAPTURE, in_signature="oa{sv}aa{sv}u", out_signature="o", sender_keyword="sender")
    def SetPointerBarriers(self, session, opts, barriers, zones, sender):
        assert zones == 1 and len(barriers) == 4
        return self.reply(sender, opts, {"failed_barriers": dbus.Array([], signature="u")})

    @dbus.service.method(CAPTURE, in_signature="oa{sv}", out_signature="h")
    def ConnectToEIS(self, session, opts):
        with socket.socket(socket.AF_UNIX) as sock:
            sock.connect(self.path)
            return dbus.types.UnixFd(sock.fileno())

    @dbus.service.method(CAPTURE, in_signature="oa{sv}", out_signature="")
    def Enable(self, session, opts):
        self.enabled = True

    @dbus.service.signal(CAPTURE, signature="oa{sv}")
    def Activated(self, session, opts):
        pass


REMOTE = "org.freedesktop.portal.RemoteDesktop"


class BothPortals(Portal):
    @dbus.service.method(REMOTE, in_signature="a{sv}", out_signature="o", sender_keyword="sender")
    def CreateSession(self, opts, sender):
        return self.reply(sender, opts, {"session_handle": dbus.String(SESSION)})

    @dbus.service.method(REMOTE, in_signature="oa{sv}", out_signature="o", sender_keyword="sender")
    def SelectDevices(self, session, opts, sender):
        return self.reply(sender, opts, {})

    @dbus.service.method(REMOTE, in_signature="osa{sv}", out_signature="o", sender_keyword="sender")
    def Start(self, session, parent, opts, sender):
        return self.reply(sender, opts, {"devices": dbus.UInt32(3)})

    @dbus.service.method(REMOTE, in_signature="oa{sv}", out_signature="h")
    def ConnectToEIS(self, session, opts):
        # This test measures delivery on the X11 server. Keep the client's
        # independent RemoteDesktop stream open while InputCapture is active.
        source, self.remote_endpoint = socket.socketpair()
        with source:
            return dbus.types.UnixFd(source.fileno())


def expect_broker(broker, expected):
    assert select.select([broker.stdout], [], [], 6)[0], f"EIS fixture did not report {expected!r}"
    assert broker.stdout.readline().strip() == expected


def until(predicate):
    deadline = time.monotonic() + 8
    while not predicate():
        if time.monotonic() >= deadline:
            raise AssertionError("timeout waiting for " + str(predicate))
        GLib.MainContext.default().iteration(False)
        time.sleep(0.001)


def check(core, fixture, directory):
    DBusGMainLoop(set_as_default=True)
    bus = dbus.SessionBus()
    name = dbus.service.BusName("org.freedesktop.portal.Desktop", bus)
    path = str(Path(directory) / "eis")
    portal = BothPortals(bus, path)
    env = dict(os.environ, XDG_RUNTIME_DIR=directory, XDG_CONFIG_HOME=directory)
    with subprocess.Popen([fixture, path], stdin=subprocess.PIPE, stdout=subprocess.PIPE, bufsize=0, env=env) as broker:
        try:
            expect_broker(broker, b"ready")
            for allowed in (False, True):
                portal.allowed = allowed
                parent, child = socket.socketpair(socket.AF_UNIX, socket.SOCK_SEQPACKET)
                with parent, child, subprocess.Popen([core, "--wayland-client-input"], stdin=child, env=env) as worker:
                    child.close()
                    try:
                        if not allowed:
                            until(lambda: worker.poll() is not None)
                            assert portal.requests == 1 and not portal.enabled
                            assert parent.recv(128) == b""
                            continue
                        until(lambda: portal.enabled)
                        expect_broker(broker, b"bound")
                        portal.Activated(SESSION, {"activation_id": dbus.UInt32(1)})
                        broker.stdin.write(b"1")
                        broker.stdin.flush()
                        parent.settimeout(5)
                        frames = []
                        while True:
                            data = parent.recv(128)
                            kind, x, y, button, mask = struct.unpack("@B3xiiHH", data)
                            if kind == 0:
                                break
                            frames.append((kind, x, y, button))
                        assert (1, 17, -9, 0) in frames and (2, 0, -120, 0) in frames, frames
                        assert [f[0] for f in frames if f[0] in (3, 4)] == [3, 4], frames
                        assert [f[:2] for f in frames if f[0] in (5, 6)] == [(5, 97), (6, 97)], frames
                    finally:
                        worker.kill()
        finally:
            broker.kill()
            portal.remove_from_connection()


def routed_test(core, fixture, directory, upstream):
    bus = dbus.SessionBus()
    name = dbus.service.BusName("org.freedesktop.portal.Desktop", bus)
    path = str(Path(directory) / "routed")
    portal = BothPortals(bus, path)
    portal.allowed = True
    with subprocess.Popen([fixture, path], stdin=subprocess.PIPE, stdout=subprocess.PIPE, bufsize=0) as broker:
        try:
            expect_broker(broker, b"ready")

            def check_route(root, server_profile, client_profile):
                display, cookie = server_profile.with_suffix(".display").read_text().splitlines()
                env = dict(os.environ, DISPLAY=display, XAUTHORITY=cookie)

                def send(sock, name, data):
                    sock.sendall(name + b"=" + base64.urlsafe_b64encode(json.dumps(data).encode()).rstrip(b"=") + b"\n")

                def read(lines, kind, predicate):
                    for line in lines:
                        name, _, data = line.strip().partition(b"=")
                        if name == kind:
                            state = json.loads(base64.urlsafe_b64decode(data + b"==="))
                            if predicate(state):
                                return state
                    raise AssertionError(kind)

                def held(down, mouse_down=None):
                    if mouse_down is None: mouse_down = down
                    for _ in range(40):
                        def state(device, button, expected):
                            output = subprocess.check_output(["xinput", "query-state", "Virtual core XTEST " + device], env=env)
                            return button + (b"=down" if expected else b"=up") in output
                        if state("keyboard", b"key[38]", down) and state("pointer", b"button[1]", mouse_down):
                            return
                        time.sleep(0.05)
                    raise AssertionError(f"Server mouse and keyboard held={down}")

                with socket.socket(socket.AF_UNIX) as server, socket.socket(socket.AF_UNIX) as client:
                    for sock, folder in [(server, root), (client, client_profile.parent)]:
                        sock.settimeout(8)
                        sock.connect(str(folder / "deskonnect-core"))
                    with server.makefile("rb") as local, client.makefile("rb") as remote:
                        offer = str(uuid.uuid4())
                        send(server, b"layoutPublish", {"machineDetails": True})
                        send(client, b"layoutIdentity", {"inputOffer": offer})
                        asked = read(local, b"inputOffer", lambda data: data["offer"] == offer)
                        read(remote, b"remoteLayout", lambda data: data.get("inputSupported") and not data.get("inputGranted"))
                        assert portal.requests == 0
                        send(server, b"layoutPublish", {"machineDetails": True, "inputGrants": {asked["session"]: offer}})
                        read(remote, b"remoteLayout", lambda data: data.get("inputGranted") == offer)
                        expect_broker(broker, b"bound")
                        for _ in range(100):
                            if portal.enabled: break
                            time.sleep(0.02)
                        assert portal.enabled
                        broker.stdin.write(b"H")
                        broker.stdin.flush()
                        held(True)
                        send(server, b"layoutPublish", {"machineDetails": True, "inputGrants": {}})
                        read(remote, b"remoteLayout", lambda data: not data.get("inputGranted"))
                        held(False)
                        expect_broker(broker, b"disconnected")

                        def switch(target):
                            subprocess.run(["xdotool", "key", "ctrl+alt+Right"], env=env, check=True)
                            read(local, b"deskFocus", lambda data: data["computer"] == target)

                        switch("TestClient")
                        send(server, b"layoutPublish", {"machineDetails": True, "inputGrants": {asked["session"]: offer},
                                                       "inputMasks": {asked["session"]: 2}})
                        read(remote, b"remoteLayout", lambda data: data.get("inputGranted") == offer)
                        assert portal.requests == 1
                        switch("TestServer")
                        expect_broker(broker, b"bound")
                        broker.stdin.write(b"H")
                        broker.stdin.flush()
                        assert portal.capabilities == 1  # XDP_INPUT_CAPABILITY_KEYBOARD
                        held(True, mouse_down=False)
                        switch("TestClient")
                        expect_broker(broker, b"disconnected")
                        held(False)

            with ThreadPoolExecutor(max_workers=1) as pool:
                def exercise(server, verify):
                    future = pool.submit(connect, Path(server), Path(core), "synergy", True, wayland_check=verify)
                    while not future.done():
                        GLib.MainContext.default().iteration(False)
                        time.sleep(0.001)
                    future.result()

                exercise(core, check_route)
                if upstream:
                    previous = portal.requests

                    def conventional_connection(root, server_profile, client_profile):
                        log = client_profile.with_suffix(".log").read_text()
                        assert "detected wayland platform" in log and portal.requests == previous

                    exercise(upstream, conventional_connection)
        finally:
            broker.kill()
            portal.remove_from_connection()


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as directory:
        check(*sys.argv[1:3], directory)
        routed_test(*sys.argv[1:3], directory, sys.argv[3] if len(sys.argv) > 3 else None)
