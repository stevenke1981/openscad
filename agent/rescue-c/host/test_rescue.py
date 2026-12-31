"""Offline only. Simulated transport, temporary files and no port enumeration."""
import struct
import tempfile
import unittest
from pathlib import Path
import zlib
from rescue import BLOCK, Esp, Nor, digest, workflow


class Memory:
    def __init__(self):
        self.data = b"Testing!"*1024
        self.reads = 0
        self.writes = 0
        self.fail = None

    def identify(self):
        return ("changed" if self.fail == "swap" and self.reads else "dev"), len(self.data)

    def read(self, file, size):
        self.reads += 1
        data = self.data
        if self.fail == self.reads:
            data = b"?" + data[1:]
        if self.fail == "short":
            data = data[:-1]
        file.write_bytes(data)
        return data

    def program(self, original, data, file):
        self.writes += 1
        if self.fail == "write":
            raise OSError("write failure")
        self.data = file.read_bytes()


class FakeSerial:
    bad = False

    def write(self, packet):
        assert zlib.crc32(packet[:-4]) == int.from_bytes(packet[-4:], "little")
        magic, op, addr = struct.unpack("<4scI", packet[:9])
        assert magic == b"ER32"
        body = {b"I": b"\xef\x40\x16", b"R": b"a"*BLOCK, b"W": b""}[op]
        if op == b"W":
            assert len(packet) == BLOCK + 13
        msg = struct.pack("<4sBIH", b"RS32", 0, addr, len(body)) + body
        self.buf = msg + struct.pack("<I", zlib.crc32(msg) ^ int(self.bad))
        return len(packet)

    def read(self, n):
        out, self.buf = self.buf[:n], self.buf[n:]
        return out


class RescueTest(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.dev = Memory()
        self.image = self.root / "firmware.bin"
        self.image.write_bytes(b"X"*8192)

    def program(self, name, **override):
        args = dict(expected=digest(self.image.read_bytes()), prior=digest(self.dev.data),
                    identifier="dev")
        args.update(override)
        return workflow(self.dev, "program", self.root/name, self.image, **args)

    def test_full(self):
        info = workflow(self.dev, "backup", self.root/"save")
        self.assertEqual(info["original"], digest(self.dev.data))
        self.assertEqual(self.dev.writes, 0)
        self.assertEqual(self.dev.reads, 2)
        self.program("write")
        self.assertEqual(self.dev.writes, 1)
        self.assertEqual(self.dev.reads, 5)
        workflow(self.dev, "verify", self.root/"read", self.image)
        with self.assertRaises(FileExistsError):
            self.program("write")

    def test_guard(self):
        for name in ("expected", "identifier", "prior"):
            with self.assertRaises(ValueError):
                self.program(name, **{name: "wrong"})
        for i, fail in enumerate(("short", "swap", 2)):
            self.dev.reads = 0
            self.dev.fail = fail
            with self.assertRaises(ValueError):
                self.program(str(i))
        self.dev.fail = None
        self.dev.data = bytes(8192)
        with self.assertRaises(ValueError):
            self.program("empty")
        self.assertEqual(self.dev.writes, 0)

    def test_stop(self):
        for i, fail in enumerate((3, "write")):
            self.dev = Memory()
            self.dev.fail = fail
            name = str(i)
            with self.assertRaises((OSError, ValueError)):
                self.program(name)
            self.assertTrue((self.root/name/"original.bin").exists())
            self.assertFalse((self.root/name/"receipt.json").exists())

    def test_framing(self):
        dev = Nor.__new__(Nor)
        dev.link = FakeSerial()
        self.assertEqual(dev.identify(), ("nor-ef4016", 4194304))
        self.assertEqual(dev.transfer(b"R", 4096), b"a"*4096)
        self.assertEqual(dev.transfer(b"W", 0, b"a"*4096), b"")
        dev.link.bad = True
        with self.assertRaisesRegex(ValueError, "checksum"):
            dev.identify()

    def test_esp(self):
        for chip in ("esp32", "esp32s3", "esp32c3"):
            esp = Esp("COM12", chip)
            self.assertIn("no-reset", esp.command)
            esp.call = lambda *_: "MAC:     00:11:22:33:44:55\nDetected flash size: 4MB\n"
            self.assertEqual(esp.identify(), (chip+"-001122334455", 4194304))
            esp.call = lambda *_: "Unknown device"
            with self.assertRaises(ValueError):
                esp.identify()


if __name__ == "__main__":
    unittest.main()
