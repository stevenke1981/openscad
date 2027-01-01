#!/usr/bin/env python3
"""Read and program flash with the TSOP48 board, and open the serial console of a router.

  python tsop48.py --port COM5 info nand
  python tsop48.py --port COM5 read nand dump.bin --twice
  python tsop48.py --port COM5 write nand dump.bin --backup before.bin
  python tsop48.py --port COM5 write nor boot.bin --offset 0x0 --backup before.bin
  python tsop48.py --port COM5 uart --baud 115200

NAND files hold page and spare bytes as they are stored. The tool does not calculate or correct ECC.
Needs Python 3.9 and pyserial.
"""
import argparse
import os
import struct
import subprocess
import sys
import threading
import time

MODES = {"off": 0, "nand": 1, "nor": 2, "spi": 3}
COMMANDS = ("hello mode nandInfo nandSet nandRead nandErase nandProgram norInfo norRead norErase norProgram "
            "spiInfo spiRead spiErase spiProgram bridge reset").split()
EXIT = b"\x01TSOP48-EXIT\x01"


class DeviceError(Exception):
    pass


def crc16(data, crc=0xFFFF):
    for byte in data:
        crc = (crc << 8 & 0xFFFF) ^ TABLE[crc >> 8 ^ byte]
    return crc


def _table():
    table = []
    for value in range(256):
        crc = value << 8
        for _ in range(8):
            crc = (crc << 1 ^ 0x1021 if crc & 0x8000 else crc << 1) & 0xFFFF
        table.append(crc)
    return table


TABLE = _table()


class Simulator:
    """The simulated board of the tests, on the pipes of a child process."""

    def __init__(self, command):
        self.process = subprocess.Popen(command, stdin=subprocess.PIPE, stdout=subprocess.PIPE)

    def write(self, data):
        self.process.stdin.write(data)
        self.process.stdin.flush()

    def read(self, size):
        return self.process.stdout.read(size) or b""

    def close(self):
        try:
            self.process.stdin.close()
        except OSError:
            pass  # it has ended already
        self.process.wait(10)
        self.process.stdout.close()
        if self.process.returncode:
            raise RuntimeError("The simulator found a fault")


def open_port(name):
    import serial
    port = serial.Serial(name, 115200, timeout=30, write_timeout=30)
    # A console that was cut off leaves the board in its bridge. Idle boards ignore this text.
    port.write(EXIT)
    time.sleep(0.2)
    port.reset_input_buffer()
    return port


class Device:
    def __init__(self, port):
        self.port = port
        name = self.ask("hello").decode("ascii", "replace")
        if name != "TSOP48 1":
            raise DeviceError(f"Unknown firmware {name!r}")

    def send(self, command, payload=b""):
        body = struct.pack("<BH", COMMANDS.index(command), len(payload)) + payload
        self.port.write(b"Q" + body + struct.pack("<H", crc16(body)))

    def frames(self):
        while True:
            head = self.port.read(4)
            if len(head) != 4 or head[:1] != b"A":
                raise DeviceError("No valid answer. Check the port, or press RESET on the board")
            status, size = head[1], struct.unpack("<H", head[2:])[0]
            body = self.port.read(size + 2)
            if len(body) != size + 2 or crc16(head[1:] + body[:size]) != struct.unpack("<H", body[size:])[0]:
                raise DeviceError("The answer was damaged")
            if status == 2:
                raise DeviceError(body[:size].decode("ascii", "replace"))
            yield body[:size]
            if status == 0:
                return

    def ask(self, command, payload=b""):
        self.send(command, payload)
        return b"".join(self.frames())


class Chip:
    """Erase units and raw access. Offsets count bytes of the file."""
    kind = ""

    def __init__(self, device):
        self.device = device
        device.ask("mode", bytes([MODES[self.kind]]))

    def check(self, offset, size):
        if offset < 0 or size <= 0 or offset + size > self.size:
            raise DeviceError(f"The range is outside the chip, which has {self.size} bytes")


class Nand(Chip):
    kind = "nand"

    def __init__(self, device, geometry=None):
        super().__init__(device)
        answer = device.ask("nandInfo")
        self.id = answer[:8]
        self.onfi, page, spare, per_block, blocks, rows = struct.unpack("<BIIIIB", answer[8:])
        if geometry:
            page, spare, per_block, blocks = geometry
            rows = 3 if per_block * blocks > 65536 else 2
            device.ask("nandSet", struct.pack("<IIIIB", page, spare, per_block, blocks, rows))
        elif not page:
            raise DeviceError(f"NAND ID {self.id.hex()} is unknown or the socket has no contact. "
                              "Give --geometry page,spare,pages,blocks from the datasheet of the chip")
        self.page, self.spare, self.per_block, self.blocks = page, spare, per_block, blocks
        self.raw = page + spare
        self.unit = self.raw * per_block
        self.size = self.unit * blocks

    def describe(self):
        return (f"NAND ID {self.id.hex()}{' ONFI' if self.onfi else ''}: {self.blocks} blocks of {self.per_block} pages, "
                f"{self.page} + {self.spare} bytes, {self.size} bytes with spare")

    def units(self, offset, size):
        self.check(offset, size)
        if offset % self.unit:
            raise DeviceError(f"NAND offsets must be a multiple of the block, {self.unit} bytes with spare")
        return [(at, self.unit) for at in range(offset, offset + size, self.unit)]

    def read(self, offset, size):
        self.check(offset, size)
        first, last = offset // self.raw, (offset + size - 1) // self.raw
        self.device.send("nandRead", struct.pack("<III", first, last - first + 1, self.raw))
        data = b"".join(self.device.frames())
        return data[offset - first * self.raw:][:size]

    def bad(self, at):
        # Makers mark a bad block in the first spare byte of page 0 or 1, some in the last page.
        row = at // self.raw
        for page in (0, 1, self.per_block - 1):
            spare = self.read((row + page) * self.raw + self.page, 1)
            if spare != b"\xff":
                return True
        return False

    def erase(self, at):
        self.device.ask("nandErase", struct.pack("<I", at // self.raw))

    def program(self, at, data):
        for i in range(0, len(data), self.raw):
            page = data[i:i + self.raw]
            if page.count(0xFF) != len(page):
                self.device.ask("nandProgram", struct.pack("<I", (at + i) // self.raw) + page)


class Nor(Chip):
    kind = "nor"

    def __init__(self, device, geometry=None):
        super().__init__(device)
        answer = device.ask("norInfo")
        maker, chip, self.size, count = struct.unpack("<BBIB", answer[:7])
        self.id = bytes((maker, chip))
        if not self.size:
            raise DeviceError(f"NOR ID {self.id.hex()} gives no CFI data. Check JP1, the adapter and the chip type")
        self.sectors, at = [], 0
        for number, size in struct.iter_unpack("<II", answer[7:7 + 8 * count]):
            for _ in range(number):
                self.sectors.append((at, size))
                at += size

    def describe(self):
        return f"NOR ID {self.id.hex()}: {self.size} bytes in {len(self.sectors)} sectors"

    def units(self, offset, size):
        self.check(offset, size)
        return [(at, n) for at, n in self.sectors if at < offset + size and at + n > offset]

    def read(self, offset, size):
        self.check(offset, size)
        return self.device.ask(self.kind + "Read", struct.pack("<II", offset, size))

    def erase(self, at):
        self.device.ask(self.kind + "Erase", struct.pack("<I", at))

    def program(self, at, data):
        for i in range(0, len(data), 256):
            part = data[i:i + 256]
            if part.count(0xFF) != len(part):
                self.device.ask(self.kind + "Program", struct.pack("<I", at + i) + part)


class Spi(Nor):
    kind = "spi"

    def __init__(self, device, geometry=None):
        Chip.__init__(self, device)
        answer = device.ask("spiInfo")
        self.id, self.size = answer[:3], struct.unpack("<I", answer[3:])[0]
        if not self.size:
            raise DeviceError(f"SPI ID {self.id.hex()} is not valid. Check the clip, and that the socket is empty")
        self.sectors = [(at, 65536) for at in range(0, self.size, 65536)]

    def describe(self):
        return f"SPI ID {self.id.hex()}: {self.size} bytes"


CHIPS = {"nand": Nand, "nor": Nor, "spi": Spi}


def report(done, total, what):
    if sys.stderr.isatty():
        print(f"\r{what} {100 * done // total}%", end="" if done < total else "\n", file=sys.stderr, flush=True)


def save(chip, offset, size, path, twice=False, step=1 << 20):
    """Writes a new file. Reading twice finds bad contacts."""
    step = step // chip.raw * chip.raw if isinstance(chip, Nand) else step
    with open(path, "xb") as file:
        for at in range(offset, offset + size, step):
            part = min(step, offset + size - at)
            data = chip.read(at, part)
            if twice and chip.read(at, part) != data:
                raise DeviceError(f"Two reads differ near {at:#x}. Clean the contacts, or the NAND has weak bits")
            file.write(data)
            report(at - offset + part, size, "read")


def bits(a, b):
    return bin(int.from_bytes(a, "little") ^ int.from_bytes(b, "little")).count("1")


def write(chip, offset, image, skip=False, allowed=0):
    """Erases, programs and reads back every touched erase unit. Returns notes for the user."""
    notes, flips = [], 0
    nand = isinstance(chip, Nand)
    if nand and len(image) % chip.raw:
        raise DeviceError(f"A NAND file needs page and spare bytes, a multiple of {chip.raw}")
    units = chip.units(offset, len(image))
    spares = [u for u in chip.units(offset, chip.size - offset)] if nand and skip else units
    position = 0
    for at, size in spares:
        if position >= len(image):
            break
        if nand:
            part = image[position:position + size]
            part += b"\xff" * (size - len(part))
            if chip.bad(at):
                notes.append(f"Block {at // chip.unit} is marked bad and was left alone")
                if not skip:
                    if part.count(0xFF) != size and part[chip.page] == 0xFF:
                        notes.append(f"The file has data for the bad block {at // chip.unit}, which is not on the chip now")
                    position += size
                continue
            position += size
        else:
            part = bytearray(chip.read(at, size))
            low, high = max(at, offset), min(at + size, offset + len(image))
            if part[low - at:high - at] == image[low - offset:high - offset]:
                position = high - offset
                report(position, len(image), "write")
                continue
            part[low - at:high - at] = image[low - offset:high - offset]
            part = bytes(part)
            position = high - offset
        chip.erase(at)
        chip.program(at, part)
        wrong = bits(chip.read(at, size), part)
        if wrong > allowed:
            raise DeviceError(f"{wrong} bits differ after writing {at:#x}. The chip is not complete")
        flips += wrong
        report(min(position, len(image)), len(image), "write")
    if position < len(image):
        raise DeviceError("Too many bad blocks, the file does not fit")
    if flips:
        notes.append(f"{flips} bits differ, within --allow-bits")
    return notes


def console(device, baud):
    """A plain terminal. Ctrl-] leaves it."""
    device.ask("bridge", struct.pack("<I", baud))
    port, stop = device.port, threading.Event()
    port.timeout = 0.05

    def show():
        while not stop.is_set():
            data = port.read(port.in_waiting or 1)
            if data:
                sys.stdout.buffer.write(data)
                sys.stdout.flush()

    reader = threading.Thread(target=show, daemon=True)
    reader.start()
    print("Console open, leave with Ctrl-]", file=sys.stderr)
    try:
        for key in keys():
            if key == b"\x1d":
                break
            port.write(key)
    finally:
        port.write(EXIT)
        stop.set()
        reader.join(1)
        port.timeout = 30


def keys():
    if os.name == "nt":
        import msvcrt
        arrows = {b"H": b"\x1b[A", b"P": b"\x1b[B", b"M": b"\x1b[C", b"K": b"\x1b[D"}
        while True:
            key = msvcrt.getch()
            yield arrows.get(msvcrt.getch(), b"") if key in (b"\x00", b"\xe0") else key
    else:
        import termios
        import tty
        fd = sys.stdin.fileno()
        old = termios.tcgetattr(fd)
        try:
            tty.setraw(fd)
            while True:
                yield os.read(fd, 1)
        finally:
            termios.tcsetattr(fd, termios.TCSADRAIN, old)


def number(text):
    return int(text, 0)


def geometry(text):
    values = [int(v, 0) for v in text.split(",")]
    if len(values) != 4:
        raise argparse.ArgumentTypeError("use page,spare,pages,blocks")
    return values


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--port", required=True, help="serial port, or sim:PROGRAM:CHIP for the simulator")
    actions = parser.add_subparsers(dest="action", required=True)
    for name in ("info", "read", "write", "verify", "erase"):
        sub = actions.add_parser(name)
        sub.add_argument("chip", choices=CHIPS)
        sub.add_argument("--geometry", type=geometry, help="NAND page,spare,pages per block,blocks")
        if name in ("read", "write", "verify"):
            sub.add_argument("file")
        if name != "info":
            sub.add_argument("--offset", type=number, default=0)
        if name in ("read", "erase"):
            sub.add_argument("--size", type=number)
        if name == "read":
            sub.add_argument("--twice", action="store_true", help="read everything twice and compare")
        if name in ("write", "erase"):
            group = sub.add_mutually_exclusive_group(required=True)
            group.add_argument("--backup", help="new file for the present content of the whole chip")
            group.add_argument("--no-backup", action="store_true")
        if name == "write":
            sub.add_argument("--skip-bad", action="store_true", help="move data past bad blocks instead of leaving gaps")
        if name in ("write", "verify"):
            sub.add_argument("--allow-bits", type=int, default=0, help="differing bits to accept in each block")
    uart = actions.add_parser("uart")
    uart.add_argument("--baud", type=int, default=115200)
    reset = actions.add_parser("reset")
    reset.add_argument("--ms", type=int, default=200)
    args = parser.parse_args(argv)

    port = Simulator(args.port[4:].rsplit(":", 1)) if args.port.startswith("sim:") else open_port(args.port)
    device = None
    try:
        device = Device(port)
        if args.action == "uart":
            console(device, args.baud)
            return 0
        if args.action == "reset":
            device.ask("reset", struct.pack("<I", args.ms))
            return 0
        chip = CHIPS[args.chip](device, args.geometry)
        print(chip.describe())
        if args.action == "read":
            save(chip, args.offset, args.size or chip.size - args.offset, args.file, args.twice)
        elif args.action == "verify":
            with open(args.file, "rb") as file:
                image = file.read()
            wrong = 0
            for at, size in chip.units(args.offset, len(image)):
                low, high = max(at, args.offset), min(at + size, args.offset + len(image))
                found = bits(chip.read(low, high - low), image[low - args.offset:high - args.offset])
                if found > args.allow_bits:
                    print(f"{found} bits differ in the block at {at:#x}")
                    wrong += 1
            print("Different" if wrong else "Same")
            return 1 if wrong else 0
        elif args.action in ("write", "erase"):
            if args.action == "write":
                with open(args.file, "rb") as file:
                    image = file.read()
                chip.units(args.offset, len(image))
            if args.backup:
                save(chip, 0, chip.size, args.backup)
            if args.action == "write":
                for note in write(chip, args.offset, image, args.skip_bad, args.allow_bits):
                    print(note)
            else:
                for at, _ in chip.units(args.offset, args.size or chip.size - args.offset):
                    if isinstance(chip, Nand) and chip.bad(at):
                        print(f"Block {at // chip.unit} is marked bad and was left alone")
                    else:
                        chip.erase(at)
            print("Done")
        return 0
    except (DeviceError, OSError) as error:
        print(f"Error: {error}", file=sys.stderr)
        return 1
    finally:
        try:
            if device and args.action not in ("uart", "reset"):
                device.ask("mode", b"\0")
        except (DeviceError, OSError):
            pass
        port.close()


if __name__ == "__main__":
    sys.exit(main())
