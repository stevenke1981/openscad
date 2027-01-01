"""Runs the host tool against the simulated board: test.py SIM."""
import io
import os
import random
import struct
import sys
import tempfile
import unittest
from contextlib import redirect_stderr, redirect_stdout

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../host"))
import tsop48 as tool  # noqa: E402

SIM = sys.argv.pop(1)


class Case(unittest.TestCase):
    def open(self, kind):
        port = tool.Simulator([SIM, kind])
        self.addCleanup(port.close)
        return tool.Device(port)

    def test_nand_identify(self):
        plain = tool.Nand(self.open("nand"))
        self.assertEqual((plain.page, plain.spare, plain.per_block, plain.blocks, plain.onfi), (2048, 64, 64, 1024, 0))
        onfi = tool.Nand(self.open("nand-onfi"))
        self.assertEqual((onfi.page, onfi.spare, onfi.per_block, onfi.blocks, onfi.onfi), (2048, 64, 64, 32, 1))
        self.assertEqual(onfi.id[:4].hex(), "c2f18095")

    def test_nand_write(self):
        chip = tool.Nand(self.open("nand-onfi"))
        image = random.Random(1).randbytes(2 * chip.unit)
        # Spare marks of good blocks stay FF.
        image = b"".join(image[i:i + 2048] + b"\xff" + image[i + 2049:i + chip.raw] for i in range(0, len(image), chip.raw))
        self.assertEqual(tool.write(chip, chip.unit, image), [])
        self.assertEqual(chip.read(chip.unit, len(image)), image)
        self.assertEqual(chip.read(0, 100), b"\xff" * 100)
        self.assertEqual(chip.read(chip.unit + 2000, 300), image[2000:2300])

    def test_nand_bad_blocks(self):
        chip = tool.Nand(self.open("nand-onfi"))
        self.assertTrue(chip.bad(5 * chip.unit))
        self.assertFalse(chip.bad(4 * chip.unit))
        image = bytearray(b"\xff" * 3 * chip.unit)
        for block in range(3):
            image[block * chip.unit:block * chip.unit + 9] = b"block%4d" % block
        notes = tool.write(chip, 4 * chip.unit, bytes(image))
        self.assertEqual(len(notes), 2)
        self.assertEqual(chip.read(6 * chip.unit, 9), b"block   2")
        self.assertTrue(chip.bad(5 * chip.unit), "the mark has to survive")
        with self.assertRaisesRegex(tool.DeviceError, "bad"):
            chip.erase(7 * chip.unit)
        # Past the bad block, the data moves up.
        tool.write(chip, 4 * chip.unit, bytes(image[:2 * chip.unit]), skip=True)
        self.assertEqual(chip.read(6 * chip.unit, 9), b"block   1")

    def test_nand_rejects(self):
        chip = tool.Nand(self.open("nand-onfi"))
        for call in (lambda: chip.device.ask("nandRead", struct.pack("<III", 32 * 64, 1, 2112)),
                     lambda: chip.device.ask("nandErase", struct.pack("<I", 3)),
                     lambda: chip.device.ask("nandProgram", struct.pack("<I", 0) + b"\0" * 2113),
                     lambda: chip.device.ask("norRead", struct.pack("<II", 0, 1)),
                     lambda: chip.device.ask("nandErase", b"\0"),
                     lambda: tool.write(chip, 0, b"\0" * 2048),
                     lambda: tool.write(chip, 2112, b"\0" * 2112)):
            self.assertRaises(tool.DeviceError, call)

    def nor(self, kind, small):
        chip = tool.Nor(self.open(kind))
        self.assertEqual(chip.size, 1 << 22)
        self.assertEqual(len(chip.sectors), 71)
        self.assertIn((small, 8192), chip.sectors)
        pattern = lambda at, n: bytes((i * 7 ^ i >> 9) & 255 for i in range(at, at + n))
        for at in (0, 0x1FFF0, 0x3FFF80):
            self.assertEqual(chip.read(at, 128), pattern(at, 128))
        image = random.Random(2).randbytes(3000)
        tool.write(chip, small + 7000, image)
        # The rest of both sectors has to survive.
        self.assertEqual(chip.read(small, 16384), pattern(small, 7000) + image + pattern(small + 10000, 6384))
        self.assertEqual(chip.read(small + 16384, 64), pattern(small + 16384, 64))

    def test_nor_bottom(self):
        self.nor("nor", 0)

    def test_nor_top(self):
        self.nor("nor-top", 0x3F0000)

    def test_spi(self):
        for kind, size in (("spi", 1 << 24), ("spi-big", 1 << 25)):
            chip = tool.Spi(self.open(kind))
            self.assertEqual(chip.size, size)
            old = chip.read(size - 65536, 65536)
            self.assertEqual(old[:3], bytes((i * 13 ^ i >> 8) & 255 for i in range(size - 65536, size - 65533)))
            image = random.Random(3).randbytes(700)
            tool.write(chip, size - 1000, image)
            self.assertEqual(chip.read(size - 65536, 65536), old[:64536] + image + old[65236:])

    def test_no_chip(self):
        for kind, chip in (("none", tool.Nor), ("none", tool.Spi), ("nor", tool.Nand)):
            with self.assertRaises(tool.DeviceError):
                chip(self.open(kind))

    def test_switch_off(self):
        # The simulator ends with an error when a pin still drives a chip without supply.
        for kind, mode in (("nand", 1), ("nor", 2), ("spi", 3)):
            device = self.open(kind)
            for value in (mode, 0, mode, 0):
                device.ask("mode", bytes([value]))

    def test_damaged_request(self):
        device = self.open("none")
        device.port.write(b"Q\x00\x00\x00\x00\x00")
        with self.assertRaisesRegex(tool.DeviceError, "damaged"):
            b"".join(device.frames())
        self.assertEqual(device.ask("hello"), b"TSOP48 1")

    def test_bridge(self):
        device = self.open("none")
        device.ask("bridge", struct.pack("<I", 115200))
        device.port.write(b"help\x01x\x01TSOP" + tool.EXIT)
        self.assertEqual(device.port.read(11), b"HELP\x01X\x01TSOP")
        self.assertEqual(device.ask("hello"), b"TSOP48 1")
        self.assertRaises(tool.DeviceError, device.ask, "bridge", struct.pack("<I", 1))

    def run_tool(self, *args):
        out, err = io.StringIO(), io.StringIO()
        with redirect_stdout(out), redirect_stderr(err):
            code = tool.main(["--port", f"sim:{SIM}:{args[0]}", *args[1:]])
        return code, out.getvalue() + err.getvalue()

    def test_command_line(self):
        with tempfile.TemporaryDirectory() as folder:
            path = os.path.join(folder, "dump.bin")
            code, text = self.run_tool("nand-onfi", "read", "nand", path, "--twice")
            self.assertEqual(code, 0, text)
            self.assertEqual(os.path.getsize(path), 32 * 64 * 2112)
            self.assertEqual(self.run_tool("nand-onfi", "verify", "nand", path)[0], 0)
            self.assertEqual(self.run_tool("nand-onfi", "read", "nand", path)[0], 1, "never overwrite a dump")
            with open(path, "r+b") as file:
                file.write(b"\0")
            code, text = self.run_tool("nand-onfi", "verify", "nand", path)
            self.assertEqual(code, 1)
            self.assertIn("8 bits", text)
            backup = os.path.join(folder, "backup.bin")
            code, text = self.run_tool("nor", "write", "nor", path, "--backup", backup)
            self.assertEqual(code, 1, "the file is larger than the chip")
            self.assertFalse(os.path.exists(backup))
            with self.assertRaises(SystemExit), redirect_stderr(io.StringIO()):
                tool.main(["--port", "x", "write", "nor", path])


if __name__ == "__main__":
    unittest.main()
