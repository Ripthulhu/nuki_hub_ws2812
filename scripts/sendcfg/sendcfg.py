import sys
import time

import serial


def wait_reply(ser, expected, timeout=15):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        reply = ser.readline().decode("utf-8", errors="replace").strip()
        if reply in expected:
            return reply
    raise TimeoutError("Hub did not confirm the restore. No restart requested.")


def send_configuration(file_path, port, baudrate=9600, delay=0.1):
    with open(file_path, encoding="utf-8") as config, serial.Serial(port, baudrate, timeout=1) as ser:
        ser.reset_input_buffer()
        ser.write(b"-- NUKI HUB CONFIG START --\n")
        wait_reply(ser, {"Receive config start"})
        for line in config:
            ser.write(line.rstrip("\r\n").encode("utf-8") + b"\n")
            time.sleep(delay)
        ser.write(b"-- NUKI HUB CONFIG END --\n")
        wait_reply(ser, {"Receive config end"})
        ser.write(b"savecfg\n")
        result = wait_reply(ser, {"Configuration saved", "No settings changed", "Configuration not saved",
                                  "Configuration partially saved", "Invalid configuration JSON; not saved"})
        if result == "Configuration saved":
            ser.write(b"reset\n")
            print("Configuration saved. Restart requested.")
        elif result == "No settings changed":
            print(result + ". No restart needed.")
        else:
            raise ValueError(result + ". No restart requested.")


if __name__ == "__main__":
    if len(sys.argv) != 3:
        sys.exit("Usage: sendcfg.py <port> <file>")
    try:
        send_configuration(sys.argv[2], sys.argv[1], 115200)
    except (OSError, ValueError, serial.SerialException) as error:
        sys.exit(str(error))
