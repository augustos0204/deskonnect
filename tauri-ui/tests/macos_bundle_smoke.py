# SPDX-FileCopyrightText: (C) 2026 Deskflow Developers
# SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception

"""Open a packaged macOS webview and verify its first call to the native controller."""

import argparse
import os
from pathlib import Path
import subprocess
import tempfile
import time


def verify(bundle):
    executable_dir = bundle.resolve(strict=True) / "Contents" / "MacOS"
    subprocess.run(["codesign", "--verify", "--deep", "--strict", str(bundle)], check=True)
    with tempfile.TemporaryDirectory() as directory:
        root = Path(directory)
        profile = root / "Deskonnect" / "Deskonnect.conf"
        profile.parent.mkdir()
        profile.write_text("[core]\ncomputerName=tauri-test\n[gui]\nstartCoreWithGui=false\n[security]\ntlsEnabled=false\n")
        env = {**os.environ, "XDG_CONFIG_HOME": directory, "XDG_STATE_HOME": directory,
               "XDG_RUNTIME_DIR": directory, "TMPDIR": directory}
        env.pop("DESKONNECT_BIN_DIR", None)
        log_path = root / "desktop.log"
        with log_path.open("wb") as log:
            process = subprocess.Popen([str(executable_dir / "deskonnect-desktop")], env=env, stdout=log, stderr=log)
            try:
                deadline = time.monotonic() + 20
                while process.poll() is None and time.monotonic() < deadline:
                    # The frontend requests a snapshot on startup. Only its Qt child writes lastVersion.
                    if "lastVersion=" in profile.read_text():
                        print("Packaged webview and native controller initialized.")
                        return
                    time.sleep(0.1)
                raise RuntimeError("Native controller failed to initialize.\n" + log_path.read_text(errors="replace"))
            finally:
                if process.poll() is None:
                    process.terminate()
                    process.wait(timeout=5)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("bundle", type=Path)
    verify(parser.parse_args().bundle)
