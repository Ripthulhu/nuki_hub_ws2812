"""A failed, partial, missing or no-op device acknowledgement must never reboot it."""
import contextlib
import io
from pathlib import Path
import runpy
import sys
import tempfile
from types import SimpleNamespace
from unittest.mock import patch


class Port:
    def __init__(self, ack):
        self.ack = ack
        self.writes = []
        self.replies = []

    def reset_input_buffer(self):
        self.replies.clear()

    def write(self, data):
        self.writes.append(data)
        reply = {b"-- NUKI HUB CONFIG START --\n": b"Receive config start",
                 b"-- NUKI HUB CONFIG END --\n": b"Receive config end",
                 b"savecfg\n": self.ack}.get(data)
        if reply:
            self.replies.append(reply)

    def readline(self):
        return self.replies.pop(0) if self.replies else b""


script = Path(__file__).resolve().parents[1] / "scripts/sendcfg/sendcfg.py"
with tempfile.TemporaryDirectory() as folder:
    backup = Path(folder)/"backup.json"
    backup.write_text('{"password":"never-print-this"}')
    for ack in (b"Configuration saved", b"No settings changed", b"Configuration partially saved",
                b"Configuration not saved", b"Invalid configuration JSON; not saved", b""):
        port = Port(ack)
        serial = SimpleNamespace(Serial=lambda *a, **k: contextlib.nullcontext(port))
        with patch.dict(sys.modules, serial=serial), patch("time.monotonic", side_effect=range(100)), contextlib.redirect_stdout(io.StringIO()) as output:
            try:
                runpy.run_path(str(script))["send_configuration"](backup, "test", delay=0)
            except (ValueError, TimeoutError):
                assert ack not in (b"Configuration saved", b"No settings changed")
            else:
                assert ack in (b"Configuration saved", b"No settings changed")
        assert (b"reset\n" in port.writes) == (ack == b"Configuration saved")
        assert "never-print-this" not in output.getvalue()
print("PASS: serial restore outcomes, timeout and secret-free output")
