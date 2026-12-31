"""Rescue C. Only run with an explicitly selected, self-powered development target."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import struct
import subprocess
import sys
import time
import zlib

BLOCK = 4096
TYPES = {"esp32", "esp32s3", "esp32c3"}


def require(value, reason):
    if not value:
        raise ValueError(reason)


def digest(data):
    return hashlib.sha256(data).hexdigest()


class Esp:
    def __init__(self, port, target, manual=False):
        self.command = [sys.executable, "-I", "-m", "esptool", "--chip", target, "--port", port,
                        "--baud", "115200", "--before", "no-reset" if manual else "default-reset",
                        "--after", "no-reset"]
        self.target = target

    def call(self, *args):
        result = subprocess.run(self.command + list(args), check=True, stdout=subprocess.PIPE,
                                env={**os.environ, "NO_COLOR": "1"})
        return result.stdout.decode("utf8", "replace")

    def identify(self):
        report = self.call("flash-id")
        mac = re.search(r"(?im)^(?:BASE )?MAC:\s*((?:[0-9a-f]{2}:){5}[0-9a-f]{2})\s*$", report)
        size = re.search(r"Detected flash size:\s*(\d+)MB", report)
        require(mac and size and int(size[1]) in (1, 2, 4, 8, 16, 32), "Unknown MAC or flash size")
        return self.target + "-" + mac[1].replace(":", "").lower(), int(size[1]) << 20

    def read(self, file, size):
        self.call("read-flash", "0", str(size), str(file))
        return file.read_bytes()

    def program(self, original, data, file):
        self.call("write-flash", "0", str(file))


class Nor:
    def __init__(self, port):
        import serial
        self.link = serial.Serial(port=None, baudrate=460800, timeout=6, write_timeout=5)
        self.link.port = port
        self.link.dtr = self.link.rts = False
        self.link.open()
        time.sleep(1.5)
        self.link.reset_input_buffer()

    def transfer(self, op, addr=0, data=b""):
        header = struct.pack("<4scI", b"ER32", op, addr) + data
        packet = header + struct.pack("<I", zlib.crc32(header))
        require(self.link.write(packet) == len(packet), "Short write")
        start = self.link.read(11)
        require(len(start) == 11, "No reply. Check MODE, UART port, power and USB cable")
        magic, status, echo, length = struct.unpack("<4sBIH", start)
        require(magic == b"RS32" and addr == echo and length <= BLOCK, "Unexpected reply")
        tail = self.link.read(length + 4)
        require(len(tail) == length + 4 and zlib.crc32(start + tail[:-4]) == int.from_bytes(tail[-4:], "little"),
                "Bad frame checksum or short reply")
        require(status == 0, f"Probe status {status}. Stop and check device, jumpers and protection")
        require(length == {b"I": 3, b"R": BLOCK, b"W": 0, b"V": 6}[op], "Bad length")
        return tail[:-4]

    def sense(self):
        mv, active, enabled = struct.unpack("<iBB", self.transfer(b"V"))
        return dict(millivolts=mv, active=bool(active), write_arm=bool(enabled))

    def identify(self):
        value = self.transfer(b"I")
        require(value in (b"\xef\x40\x16", b"\xef\x40\x17", b"\xef\x40\x18", b"\xef\x60\x17"), "Unsupported SPI NOR")
        return "nor-" + value.hex(), 1 << value[2]

    def read(self, file, size):
        with file.open("xb") as dest:
            for i in range(0, size, BLOCK):
                dest.write(self.transfer(b"R", i))
        return file.read_bytes()

    def program(self, original, data, file):
        for i in range(0, len(data), BLOCK):
            chunk = data[i:i+BLOCK]
            if chunk != original[i:i+BLOCK]:
                self.transfer(b"W", i, chunk)


def workflow(device, action, folder, image=None, expected=None, identifier=None, prior=None):
    require(action in ("backup", "verify", "program"), "Invalid action")
    folder.mkdir(mode=0o700)
    identity, size = device.identify()
    print(identity, size, "bytes", flush=True)
    if action != "backup":
        require(image and image.stat().st_size == size, f"Use a full {size}-byte raw image")
        data = image.read_bytes()
        require(len(data) == size, "Image size changed")
        if action == "program":
            require(identifier == identity and expected == digest(data), "Review target ID and image SHA-256")
            require(data != b"\xff"*size and data != bytes(size), "Blank image rejected")
    first = device.read(folder / "original.bin", size)
    require(len(first) == size, "Short backup")
    if action != "verify":
        require(device.identify() == (identity, size), "Target changed")
        require(device.read(folder / "second.bin", size) == first, "Backups differ. Write blocked")
    blank = first == bytes(size) or first == b"\xff"*size
    if action == "program":
        require(not blank, "Uniform backup. Check bus, power and original device")
        require(prior == digest(first), "Original differs from reviewed backup. Write blocked")
        require(device.identify() == (identity, size), "Target changed")
        if first != data:
            staged = folder / "reviewed.bin"
            with staged.open("xb") as f:
                f.write(data)
            require(staged.read_bytes() == data, "Image staging error")
            device.program(first, data, staged)
        require(device.identify() == (identity, size), "Target changed during write")
        require(device.read(folder / "readback.bin", size) == data, "Final readback mismatch")
    elif action == "verify":
        require(first == data, "Readback mismatch")
    receipt = {"action": action, "target": identity, "bytes": size, "original": digest(first), "uniform": blank}
    if action != "backup":
        receipt["verified"] = digest(data)
    (folder / "receipt.json").write_text(json.dumps(receipt, indent=2), encoding="utf8")
    return receipt


def socket_port(port):
    from serial.tools import list_ports
    require(any(p.device == port and (p.vid, p.pid) == (0x303A, 0x1001)
                for p in list_ports.comports()), "Select the Rev C socket-mode USB serial device")


class Demo:
    """Volatile, fixed-size fixture. No device discovery and no hardware."""
    data = bytes(range(256)) * 32

    def identify(self):
        return "demo-revc", len(self.data)

    def read(self, file, size):
        with file.open("xb") as out:
            out.write(self.data)
        return self.data

    def program(self, original, data, file):
        self.data = file.read_bytes()


def main():
    if sys.argv[1:] == ["ports"]:
        from serial.tools import list_ports
        print(json.dumps([dict(port=p.device, pid=p.pid) for p in list_ports.comports()
                          if p.vid == 0x303A and p.pid in (0x1001, 0x1002)]))
        return
    if sys.argv[1:] == ["doctor"]:
        from importlib.metadata import version
        print(json.dumps({"esptool": version("esptool"), "pyserial": version("pyserial")}))
        return
    if len(sys.argv) == 3 and sys.argv[1] == "sense":
        socket_port(sys.argv[2])
        device = Nor(sys.argv[2])
        try:
            print(json.dumps(device.sense()))
        finally:
            device.link.close()
        return
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("target", choices=sorted(TYPES | {"nor", "demo"}))
    parser.add_argument("action", choices=["backup", "verify", "program"])
    parser.add_argument("port")
    parser.add_argument("new_directory", type=Path)
    parser.add_argument("--volts", type=float, required=True)
    parser.add_argument("--image", type=Path)
    parser.add_argument("--target-id")
    parser.add_argument("--sha256")
    parser.add_argument("--original-sha256")
    parser.add_argument("--manual", action="store_true", help="target already in ROM loader")
    args = parser.parse_args()
    require(3.15 <= args.volts <= 3.45 or (args.target == "nor" and 1.70 <= args.volts <= 1.92),
            "Invalid voltage for target")
    if args.target == "nor":
        socket_port(args.port)
    require(re.fullmatch(r"COM[1-9]\d*|/dev/(tty|cu\.)[\w.-]+", args.port), "Select one local port")
    require(not args.new_directory.exists(), "New directory required")
    if args.action == "program":
        require(args.target_id and args.sha256 and args.original_sha256 and args.image,
                "Supply target ID, original and new SHA-256 and full image")
    if args.target == "demo":
        print(json.dumps(workflow(Demo(), args.action, args.new_directory, args.image,
                                  args.sha256, args.target_id, args.original_sha256)))
        return
    if args.target in TYPES:
        from serial.tools import list_ports
        require(any(p.device == args.port and (p.vid, p.pid) == (0x303A, 0x1002)
                    for p in list_ports.comports()), "Select the native ESP USB Bridge CDC port, not U1 UART")
    dev = Nor(args.port) if args.target == "nor" else Esp(args.port, args.target, args.manual)
    try:
        if isinstance(dev, Nor):
            state = dev.sense()
            require(state["active"] and abs(state["millivolts"] - args.volts*1000) <= 160,
                    "Check actual socket voltage, M, JP4 and JP5")
            require(state["write_arm"] == (args.action == "program"), "Check physical W jumper")
        print(json.dumps(workflow(dev, args.action, args.new_directory, args.image, args.sha256, args.target_id,
                       args.original_sha256)))
    finally:
        if isinstance(dev, Nor):
            dev.link.close()


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, subprocess.SubprocessError) as error:
        sys.exit(f"Stopped. Keep all existing backups. {error}")
