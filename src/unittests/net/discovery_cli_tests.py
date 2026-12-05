# SPDX-FileCopyrightText: (C) 2026 Deskflow Developers
# SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception

"""Black-box tests for the installed CLI contract, using loopback peers only."""

import contextlib
import hashlib
import json
import os
from pathlib import Path
import shutil
import socket
import ssl
import struct
import subprocess
import sys
import tempfile
import threading
import time
import unittest

CORE = Path(sys.argv.pop(1)).resolve()
HELLO = struct.pack("!I7sHH", 11, b"Barrier", 1, 8)


class Peer:
    def __init__(self, greeting=HELLO, tls_context=None):
        self.listener = socket.socket()
        self.listener.bind(("127.0.0.1", 0))
        self.listener.listen()
        self.listener.settimeout(0.2)
        self.port = self.listener.getsockname()[1]
        self.greeting = greeting
        self.tls_context = tls_context
        self.replies = []
        self.closed = threading.Event()
        self.thread = threading.Thread(target=self.serve, daemon=True)
        self.thread.start()

    def serve(self):
        while not self.closed.is_set():
            try:
                connection, _ = self.listener.accept()
            except socket.timeout:
                continue
            except OSError:
                return
            try:
                with contextlib.ExitStack() as stack:
                    sock = stack.enter_context(connection)
                    sock.settimeout(4)
                    if self.tls_context:
                        sock = stack.enter_context(self.tls_context.wrap_socket(sock, server_side=True))
                    sock.sendall(self.greeting[:5])
                    time.sleep(0.02)
                    sock.sendall(self.greeting[5:])
                    self.replies.append(sock.recv(128))
            except (OSError, ssl.SSLError):
                pass

    def close(self):
        self.closed.set()
        self.listener.close()
        self.thread.join(5)


class DiscoveryCLI(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.env = {**os.environ, "XDG_CONFIG_HOME": str(self.root), "XDG_STATE_HOME": str(self.root)}
        self.profile = self.root / "Deskonnect" / "Deskonnect.conf"
        self.profile.parent.mkdir()

    def peer(self, *args):
        peer = Peer(*args)
        self.addCleanup(peer.close)
        return peer

    def discover(self, peers, tls=False, known=True):
        hosts = ",".join(f"127.0.0.1:{p.port}" for p in peers)
        self.profile.write_text(f'[client]\nremoteHost="{hosts}"\n[security]\ntlsEnabled={str(tls).lower()}\n')
        command = [str(CORE), "discover", "--json", "--settings", str(self.profile)]
        if known:
            command.append("--known")
        result = subprocess.run(command, env=self.env, capture_output=True, text=True, timeout=12)
        self.assertEqual(result.returncode, 0, result.stderr)
        data = json.loads(result.stdout)
        self.assertEqual(data["schemaVersion"], 1)
        self.assertIsInstance(data["servers"], list)
        # A developer machine may also hear genuine announcements. Match only our fixtures.
        return [row for row in data["servers"] if row["host"] == "127.0.0.1" and row["port"] in {p.port for p in peers}]

    def test_fragmented_greetings_and_deduplication(self):
        barrier = self.peer()
        synergy = self.peer(struct.pack("!I7sHH", 11, b"Synergy", 1, 6))
        unsupported = self.peer(struct.pack("!I7sHH", 11, b"Barrier", 1, 2))
        other = self.peer(b"unrelated service\n")
        rows = self.discover([barrier, synergy, barrier, unsupported, other])
        self.assertCountEqual(rows, [
            dict(name="127.0.0.1", host="127.0.0.1", port=peer.port, protocol=protocol, os="unknown", tls=False)
            for peer, protocol in [(barrier, "barrier"), (synergy, "synergy")]
        ])
        self.assertEqual(barrier.replies, [b""])
        self.assertEqual(synergy.replies, [b""])

    def test_passive_mode(self):
        peer = self.peer()
        self.assertEqual(self.discover([peer], known=False), [])
        self.assertEqual(peer.replies, [])

    @unittest.skipUnless(shutil.which("openssl") and os.name != "nt", "requires openssl and private profile TLS store")
    def test_tls_requires_matching_fingerprint(self):
        cert, key = self.root / "cert.pem", self.root / "key.pem"
        subprocess.run(["openssl", "req", "-x509", "-newkey", "rsa:2048", "-nodes", "-days", "1",
                        "-subj", "/CN=symless.com/O=Symless", "-keyout", str(key), "-out", str(cert)],
                       check=True, capture_output=True)
        server = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        server.load_cert_chain(str(cert), str(key))
        peer = self.peer(HELLO, server)
        store = self.profile.parent / "tls" / "trusted-servers"
        store.parent.mkdir()
        store.write_text("v2:sha256:" + "00" * 32 + "\n")
        self.assertEqual(self.discover([peer], tls=True), [])
        digest = hashlib.sha256(ssl.PEM_cert_to_DER_cert(cert.read_text())).hexdigest()
        store.write_text(f"v2:sha256:{digest}\n")
        rows = self.discover([peer], tls=True)
        self.assertEqual(len(rows), 1)
        self.assertTrue(rows[0]["tls"])
        self.assertEqual(rows[0]["product"], "synergy")
        self.assertEqual(rows[0]["protocol"], "barrier")


if __name__ == "__main__":
    unittest.main()
