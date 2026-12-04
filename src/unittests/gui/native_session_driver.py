"""Drive the native Tauri session in isolation, without a webview or input capture."""
import ctypes
import sys
import threading

session = ctypes.CDLL(sys.argv[1])
callback_type = ctypes.CFUNCTYPE(None, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_size_t)
session.deskonnect_session_run.argtypes = [ctypes.c_char_p, ctypes.c_int, callback_type, ctypes.c_void_p]
session.deskonnect_session_submit.argtypes = [ctypes.c_char_p, ctypes.c_size_t]


@callback_type
def output(context, data, size):
    sys.stdout.buffer.write(ctypes.string_at(data, size) + b"\n")
    sys.stdout.buffer.flush()


def input_commands():
    for line in sys.stdin.buffer:
        session.deskonnect_session_submit(line, len(line))
        if b'"quit"' in line:
            return
    cmd = b'{"action":"quit"}'
    session.deskonnect_session_submit(cmd, len(cmd))


threading.Thread(target=input_commands, daemon=True).start()
sys.exit(session.deskonnect_session_run(sys.executable.encode(), int("--reset" in sys.argv[2:]), output, None))
