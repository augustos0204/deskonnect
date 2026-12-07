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

driver = [sys.executable, str(Path(__file__).with_name("native_session_driver.py")), sys.argv[1]]

with tempfile.TemporaryDirectory() as directory:
    root = Path(directory)
    settings = root / "Deskonnect"
    settings.mkdir()
    (settings / "Deskonnect.conf").write_text(
        "[core]\ncomputerName=bridge-test\nport=25302\ncoreMode=2\n"
        r"[internalConfig]" "\n" r"screens\size=2" "\n" r"screens\1\name=Atlas" "\n" r"screens\2\name=bridge-test" "\n"
        f"[security]\ncertificate={root / 'identity.pem'}\ntlsEnabled=false\n[gui]\nstartCoreWithGui=false\n"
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
        result = subprocess.run(driver, capture_output=True, text=True, env=env,
                                input="".join(json.dumps(request) + "\n" for request in requests), timeout=10)
        assert upstream_socket.is_socket(), "Deskonnect removed the upstream GUI socket"
        assert upstream.read_text() == upstream_settings, "Deskonnect wrote to the upstream profile"
    if result.returncode:
        raise RuntimeError(f"Desktop session exited with code {result.returncode}: {result.stderr}")
    events = [json.loads(line) for line in result.stdout.splitlines()]
    states = [item["value"] for item in events if item["type"] == "state"]
    assert any(s["process"] == "Stopped" and s["name"] == "bridge-test" and s["port"] == 25302
               for s in states), events
    assert any(s.get("screens") == [
        {"name": "Atlas", "column": 0, "row": 0, "local": False},
        {"name": "bridge-test", "column": 1, "row": 0, "local": True},
    ] for s in states), states
    assert any(item["type"] == "error" for item in events), events
    assert any(item["type"] == "log" and "first requested snapshot" in item["value"] for item in events), events

    # Apply a server-side drop, reject a stale concurrent write, and reopen the saved geometry.
    with subprocess.Popen(driver, stdin=subprocess.PIPE,
                          stdout=subprocess.PIPE, text=True, env=env) as bridge:
        try:
            def read_event(kind):
                for line in bridge.stdout:
                    event = json.loads(line)
                    if event["type"] == kind:
                        return event["value"]
                    if event["type"].lower().endswith("error"):
                        raise AssertionError((kind, event))
                raise AssertionError("bridge closed")

            def send(command):
                bridge.stdin.write(json.dumps(command) + "\n")
                bridge.stdin.flush()

            state = read_event("state")
            machine = state["machines"][state["name"]]
            assert machine["product"] == "deskonnect", machine
            assert machine["hostname"] and machine["os"] in ("windows", "macos", "linux", "freebsd", "unknown")
            assert not state["shareUser"] and not machine["user"]
            send({"action": "shareUser", "enabled": True})
            shared = read_event("state")
            assert shared["shareUser"] and shared["machines"][state["name"]]["user"] == shared["localUser"]
            send({"action": "shareUser", "enabled": False})
            private = read_event("state")
            assert not private["machines"][state["name"]]["user"]
            assert private["revision"] == state["revision"]
            options = state["clientOptions"]
            changed_options = dict(options, **{"client/xScrollScale": 2.5, "client/invertYScroll": True})
            send({"action":"saveClientOptions", "options": changed_options})
            assert read_event("state")["clientOptions"] == changed_options
            send({"action":"saveClientOptions", "options": dict(changed_options, **{"client/xScrollScale": 20})})
            assert "salvar" in read_event("error")
            send({"action":"snapshot"})
            assert read_event("state")["clientOptions"] == changed_options
            application = dict(state["application"])
            application["closeToTray"] = True
            application["core/preventSleep"] = not application["core/preventSleep"]
            send({"action":"saveApplication","original":state["application"],"options":application})
            assert read_event("state")["application"] == application
            assert read_event("applicationSaved")
            if sys.platform == "darwin":
                send({"action":"closeWindow"})
                assert read_event("window") == "hide"
            network = dict(state["network"], address="127.0.0.1", port=25303)
            send({"action":"saveNetwork","original":state["network"],"options":dict(network,port=70000)})
            assert "porta" in read_event("networkError")
            send({"action":"saveNetwork","original":state["network"],"options":network})
            assert read_event("state")["network"] == network
            assert read_event("networkSaved")
            assert Path(network["certificate"]) == root / "identity.pem"
            send({"action":"regenerateCertificate","bits":2048,"original":network})
            identity = read_event("state")
            assert len(identity["fingerprint"].split(":")) == 32
            assert read_event("networkSaved")
            assert (root / "identity.pem").is_file()
            diagnostic = dict(state["diagnostics"], level="DEBUG", toFile=True, file=str(root / "server.log"))
            send({"action":"saveDiagnostics","original":state["diagnostics"],"options":diagnostic})
            assert read_event("state")["diagnostics"] == diagnostic
            assert read_event("diagnosticSaved")
            send({"action":"saveDiagnostics","original":diagnostic,"options":dict(diagnostic,file="")})
            assert "arquivo" in read_event("diagnosticError")
            editor = state["serverOptions"]
            assert editor["navigationKeys"] == ["Control+Alt+Right", "Control+Alt+Up", "Control+Meta"]
            editor["navigationKeys"][0] = "Ctrl+Shift+Right"
            editor["options"]["server/clipboardSize"] = 8
            editor["options"]["server/enableSwitchDoubleTap"] = True
            editor["aliases"]["Atlas"] = ["studio-pc"]
            editor["keyboards"]["Atlas"]["modifiers"][0] = 2
            editor["keyboards"]["Atlas"]["weakFocus"] = True
            editor["corners"]["Atlas"] = {"size":12,"blocked":[True,False,True,False]}
            editor["shortcuts"] = [{"key":"Control+F2","actions":[
                {"type":3,"screen":"Atlas","release":False},
                {"type":6,"lock":2,"release":True}]},
                {"key":"Mouse3","actions":[{"type":9,"release":True,"key":"Mouse2","targets":[]}]},
                {"key":"Alt+a","actions":[{"type":0,"release":False,"key":"Shift+F4","targets":["Atlas"]}]}]
            save = {"action":"saveServerOptions","revision":state["editorRevision"],"options":editor}
            send(save)
            saved = read_event("state")
            assert saved["editorRevision"] != state["editorRevision"]
            expected_editor = saved["serverOptions"]
            assert expected_editor["navigationKeys"][0] == "Control+Shift+Right"
            assert expected_editor["aliases"]["Atlas"] == ["studio-pc"]
            assert expected_editor["options"] == editor["options"]
            assert expected_editor["corners"] == editor["corners"]
            assert expected_editor["keyboards"] == editor["keyboards"]
            actions = expected_editor["shortcuts"][0]["actions"]
            assert actions[0]["screen"] == "Atlas" and actions[1]["release"]
            assert read_event("serverEditorSaved")
            send({"action":"exportServer"})
            exported = read_event("serverExport")
            assert "keystroke(Control+F2) = switchToScreen(Atlas);lockCursorToScreen(off)" in exported, exported
            assert "mousebutton(3) = ;mouseUp(2)" in exported and "keyDown(Shift+F4,Atlas)" in exported
            assert "keystroke(Control+Super) = chooseScreen()" in exported
            assert "keystroke(Control+Shift+Right) = switchToNextScreen()" in exported
            assert "section: links" in exported and "Atlas:" in exported
            # A stale form and an invalid later field must leave the whole profile intact.
            send(save)
            assert "mudou" in read_event("serverEditorError")
            save["revision"] = saved["editorRevision"]
            send(dict(save, options=dict(editor, navigationKeys=["Ctrl+Alt+Up","Alt+Control+Up","Control+Meta"])))
            assert "diferente" in read_event("serverEditorError")
            send(dict(save, options=dict(editor, navigationKeys=["Ctrl+Meta+Right","Ctrl+Alt+Up","Control+Meta"])))
            assert "seletor" in read_event("serverEditorError")
            editor["options"]["server/clipboardSize"] = 9
            editor["shortcuts"][0]["actions"][0]["screen"] = "unknown"
            send(save)
            assert "destino" in read_event("serverEditorError")
            editor["aliases"]["Atlas"] = ["BRIDGE-TEST"]
            send(save)
            assert "Alias" in read_event("serverEditorError")
            send({"action":"snapshot"})
            assert read_event("state")["serverOptions"] == expected_editor
            external = root / "external.conf"
            external.write_text(exported)
            source = {"external":True, "file":str(external)}
            send({"action":"saveSource","original":state["configSource"],"options":source})
            assert read_event("state")["externalConfig"]
            assert read_event("sourceSaved")
            send(save)
            assert "leitura" in read_event("serverEditorError")
            send({"action":"saveSource","original":source,"options":state["configSource"]})
            internal = read_event("state")
            assert not internal["externalConfig"] and external.read_text() == exported
            assert read_event("sourceSaved")
            state["revision"] = internal["revision"]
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

    # A new controller must load both the saved geometry and the advanced profile.
    with subprocess.Popen(driver, stdin=subprocess.PIPE,
                          stdout=subprocess.PIPE, text=True, env=env) as bridge:
        try:
            for action in ["snapshot", "snapshot", "quit"]:
                bridge.stdin.write(json.dumps({"action": action}) + "\n")
            bridge.stdin.flush()
            assert bridge.wait(timeout=6) == 0
            events = [json.loads(line) for line in bridge.stdout]
            assert not any(event["type"] == "error" for event in events), events
            assert any(e["type"] == "state" and e["value"]["screens"] == changed["screens"] for e in events)
            assert any(e["type"] == "state" and e["value"]["serverOptions"] == expected_editor for e in events)
            assert sum(event["type"] == "state" for event in events) >= 2, events
            assert {"type": "window", "value": "quit"} in events
        finally:
            if bridge.poll() is None:
                bridge.kill()

    with subprocess.Popen(driver, stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True, env=env) as bridge:
        state = read_event("state")

        def profile_request(action, **fields):
            send(dict(action=action, revision=state["revision"], editor=state["editorRevision"], **fields))

        profile_request("removeComputer", name=state["name"])
        assert "local" in read_event("profileError")
        profile_request("renameComputer", name="Atlas", replacement="studio-pc")
        assert "alias" in read_event("profileError")
        profile_request("renameComputer", name="Atlas", replacement="Orion")
        renamed = read_event("state")
        assert read_event("profileSaved")
        assert renamed["serverOptions"]["aliases"]["Orion"] == ["studio-pc"]
        assert renamed["serverOptions"]["keyboards"]["Orion"]["weakFocus"]
        assert renamed["serverOptions"]["shortcuts"][0]["actions"][0]["screen"] == "Orion"
        assert renamed["serverOptions"]["shortcuts"][2]["actions"][0]["targets"] == ["Orion"]
        profile_request("removeComputer", name="Orion")
        assert read_event("profileError")
        state = renamed
        profile_request("removeComputer", name="Orion")
        state = read_event("state")
        assert read_event("profileSaved")
        assert [item["name"] for item in state["screens"]] == [state["name"]]
        assert [len(item["actions"]) for item in state["serverOptions"]["shortcuts"]] == [1, 1]
        profile_request("renameComputer", name=state["name"], replacement="Local-PC")
        state = read_event("state")
        assert read_event("profileSaved") and state["name"] == "Local-PC"
        cert = root / "identity.pem"
        identity_bytes = cert.read_bytes()
        trust = settings / "tls" / "trusted-servers"
        trust.parent.mkdir(exist_ok=True)
        trust.write_bytes(b"existing trusted peer\n")
        profile_request("resetProfile")
        state = read_event("state")
        assert read_event("profileSaved")
        assert not state["serverOptions"]["shortcuts"] and state["name"] != "Local-PC"
        assert state["port"] == 24800 and cert.read_bytes() == identity_bytes
        assert trust.read_bytes() == b"existing trusted peer\n"
        assert external.read_text() == exported and upstream.read_text() == upstream_settings
        send({"action": "quit"})
        assert bridge.wait(timeout=6) == 0

    # The public --reset command also clears credentials inside this isolated profile.
    result = subprocess.run(driver + ["--reset"], input='{"action":"snapshot"}\n', text=True,
                            env=env, capture_output=True, timeout=10, check=True)
    assert not trust.exists()
    assert cert.read_bytes() == identity_bytes and upstream.read_text() == upstream_settings
