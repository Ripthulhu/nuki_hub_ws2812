"""Compile the real OLED renderer, capture I2C bytes and verify readable frames.

Requires g++ and Node.js. Host checks do not measure physical ESP32 frame rate.
"""
import shutil
import subprocess
import tempfile
from pathlib import Path

root = Path(__file__).resolve().parents[1]
host = root / "test/oled"
with tempfile.TemporaryDirectory(prefix="nuki-oled-check-") as folder:
    work = Path(folder)
    captures = work / "host"
    captures.mkdir()
    # Copy only the production renderer so quoted includes resolve to host stubs.
    for name in ("Ssd1306StatusDisplay.cpp", "Ssd1306StatusDisplay.h"):
        shutil.copyfile(root / "src" / name, work / name)
    shutil.copyfile(host / "run.mjs", captures / "run.mjs")
    binary = captures / "renderer-test"
    subprocess.run([
        "g++", "-std=c++17", "-O2", "-DHOST_NATIVE", "-fno-builtin",
        "-I", str(host / "stubs"), "-I", str(work),
        str(work / "Ssd1306StatusDisplay.cpp"), str(host / "renderer_harness.cpp"),
        str(host / "native.cpp"), "-o", str(binary),
    ], check=True)
    subprocess.run([str(binary)], cwd=captures, check=True)
    subprocess.run(["node", str(captures / "run.mjs")], cwd=captures, check=True)
