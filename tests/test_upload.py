"""Run from the repository root: python3 -m unittest discover -s tests -v."""
import importlib.util
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest

from tools import upload

ROOT = Path(__file__).resolve().parents[1]


def image_bytes(slot, size):
    base = upload.SLOTS[slot]
    return struct.pack("<II", 0x20020000, base + upload.VECTOR_BYTES + 1) + bytes(i % 256 for i in range(size - 8))


class ResponsePort:
    """Deterministic injected serial replies, including a missing acknowledgement."""
    def __init__(self, replies):
        self.replies = iter(replies)
        self.sent = []

    def write(self, frame):
        self.sent.append(frame)
        return len(frame)

    def read_until(self, delimiter, limit):
        return next(self.replies, b"")


class ImageTests(unittest.TestCase):
    def test_crc_word_endianness_and_ff_padding(self):
        for blob, expected in [(b"", 0xffffffff), (b"\xff" * 4, 0),
                               (bytes.fromhex("78563412"), 0xdf8a8a2b),
                               (b"123456789", 0xd9020d98)]:
            self.assertEqual(upload.stm32_crc(blob), expected)

    def test_vectors_and_length(self):
        with tempfile.TemporaryDirectory() as tmp:
            p = Path(tmp, "image.bin")
            p.write_bytes(image_bytes("A", 513))
            self.assertEqual(upload.load_image("A", p).slot, "A")
            with self.assertRaises(upload.UploadError):
                upload.load_image("B", p)
            base = upload.SLOTS["A"]
            for sp, reset in [(0x20000000, base+453), (0x20020008, base+453),
                              (0x20000200, base+453), (0x20000204, base+453), (0x20020000, base+1),
                              (0x20020000, base+452), (0x20020000, base+513)]:
                p.write_bytes(struct.pack("<II", sp, reset) + bytes(505))
                with self.subTest(sp=sp, reset=reset), self.assertRaises(upload.UploadError):
                    upload.load_image("A", p)
            for invalid in (b"\x7fELF" + bytes(100), bytes(7), image_bytes("A", upload.SLOT_SIZE + 1)):
                p.write_bytes(invalid)
                with self.assertRaises(upload.UploadError):
                    upload.load_image("A", p)

    def test_lost_final_ack_is_ambiguous_and_never_retried(self):
        port = ResponsePort([b"OK\n"] * 5 + [b""])
        data = image_bytes("A", 454)
        with self.assertRaises(upload.CommitUnknown):
            upload.stage(port, upload.Image("A", data, upload.stm32_crc(data)))
        self.assertEqual(port.sent.count(b"END\n"), 1)

    def test_data_error_stops_before_commit(self):
        port = ResponsePort([b"OK\n", b"ERR\n"])
        data = image_bytes("A", 454)
        with self.assertRaises(upload.DeviceRejected):
            upload.stage(port, upload.Image("A", data, upload.stm32_crc(data)))
        self.assertNotIn(b"END\n", port.sent)

    def test_discovery_and_delayed_duplicate_ready(self):
        port = ResponsePort([b"unknown command\r\n", b"READY B\r\n", b"READY B\n"] +
                            [b"OK\n"] * 5 + [b"STAGED\n"])
        self.assertEqual(upload.discover(port, 1), "B")
        data = image_bytes("B", 454)
        upload.stage(port, upload.Image("B", data, upload.stm32_crc(data)))


class ProtocolTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(cls.tmp.cleanup)
        cls.peer = Path(cls.tmp.name) / "protocol_peer"
        subprocess.run([os.environ.get("HOSTCC", "cc"), "-std=c11", "-Wall", "-Wextra", "-Werror",
                        "-Iboot", "-Ishared", "tests/protocol_peer.c", "boot/protocol.c",
                        "shared/journal.c", "-o", str(cls.peer)], check=True, cwd=ROOT)

    def exchange(self, commands, slot="A"):
        result = subprocess.run([self.peer, slot], input="\n".join(commands) + "\n",
                                text=True, capture_output=True, check=True, timeout=5)
        return result.stdout.splitlines()

    def test_parser_programs_short_final_word(self):
        data = image_bytes("B", 515)
        commands = ["HELLO", f"BEGIN B 515 {upload.stm32_crc(data):08X}"]
        commands.extend(f"DATA {i} {data[i:i+128].hex()}" for i in range(0, len(data), 128))
        self.assertEqual(self.exchange([*commands, "END"], "B"), ["READY B", *(["OK"] * 6), "STAGED"])

    def test_parser_programs_last_word_of_full_slot(self):
        data = image_bytes("A", upload.SLOT_SIZE)
        commands = ["HELLO", f"BEGIN A {len(data)} {upload.stm32_crc(data):08X}"]
        commands.extend(f"DATA {i} {data[i:i+128].hex()}" for i in range(0, len(data), 128))
        replies = self.exchange([*commands, "END"])
        self.assertEqual(replies[0], "READY A")
        self.assertEqual(replies[1:-1], ["OK"] * (1 + len(data) // 128))
        self.assertEqual(replies[-1], "STAGED")

    def test_parser_rejects_crc_or_linked_slot_mismatch(self):
        for data, crc in [(image_bytes("A", 512), 0), (image_bytes("B", 512), None)]:
            if crc is None:
                crc = upload.stm32_crc(data)
            commands = ["HELLO", f"BEGIN A 512 {crc:08X}"]
            commands.extend(f"DATA {i} {data[i:i+128].hex()}" for i in range(0, 512, 128))
            self.assertEqual(self.exchange([*commands, "END"]), ["READY A", *(["OK"] * 5), "ERR"])

    def test_parser_rejects_invalid_order_size_slot_and_hex(self):
        begin = "BEGIN A 512 ABCD1234"
        for commands in [["BEGIN B 512 ABCD1234"], ["BEGIN A 131073 ABCD1234"], ["BEGIN A 453 ABCD1234"],
                         [begin, "DATA 4 aabbccdd"], [begin, "DATA 0 zz"], [begin, "END"],
                         [begin, "DATA 0 abc"], [begin, "DATA 0 " + "ff" * 129],
                         [begin, "DATA 0 ff"], [begin, "DATA 0 aabbccdd", "DATA 0 aabbccdd"]]:
            with self.subTest(commands=commands):
                self.assertEqual(self.exchange(["HELLO", *commands])[-1], "ERR")

    def test_reconnect_discards_incomplete_transfer(self):
        data = image_bytes("A", 454)
        commands = ["HELLO", "BEGIN A 512 AAAAAAAA", "DATA 0 ffffffff", "HELLO", "END", "HELLO",
                    f"BEGIN A 454 {upload.stm32_crc(data):08X}"]
        commands.extend(f"DATA {i} {data[i:i+128].hex()}" for i in range(0, 454, 128))
        self.assertEqual(self.exchange([*commands, "END"]),
                         ["READY A", "OK", "OK", "READY A", "ERR", "READY A", *(["OK"] * 5), "STAGED"])

    def test_pyserial_cli_to_c_bootloader_parser(self):
        binary_directory = os.environ.get("SENTINEL_BIN_DIR")
        if os.name != "posix" or not importlib.util.find_spec("serial"):
            reason = "POSIX pseudo-terminal and pyserial required for CLI integration"
            if binary_directory:
                self.fail(reason)
            self.skipTest(reason)
        import pty
        import tty

        paths = {}
        for slot in upload.SLOTS:
            if binary_directory:
                paths[slot] = Path(binary_directory, f"app_{slot.lower()}.bin").resolve()
                self.assertTrue(paths[slot].is_file(), paths[slot])
            else:
                paths[slot] = Path(self.tmp.name, f"app_{slot}.bin")
                paths[slot].write_bytes(image_bytes(slot, 1031))
        for offered, expected_slot, expected_status in (("B", "A", 1), ("A", "A", 0), ("B", "B", 0)):
            with self.subTest(offered=offered, expected_slot=expected_slot):
                master, slave = pty.openpty()
                try:
                    tty.setraw(slave)
                    peer_command = [self.peer, offered]
                    if offered == "B":
                        peer_command.append("reset-after-first-probe")
                    with subprocess.Popen(peer_command, stdin=master, stdout=master) as peer:
                        try:
                            result = subprocess.run(
                                [sys.executable, "tools/upload.py", "--port", os.ttyname(slave),
                                 "--slot-a", paths["A"], "--slot-b", paths["B"],
                                 "--wait", "2", "--expect-target", expected_slot], cwd=ROOT,
                                text=True, capture_output=True, timeout=8)
                            self.assertEqual(result.returncode, expected_status, result.stderr)
                            if expected_status == 0:
                                self.assertIn(f"Slot {offered} staged", result.stdout)
                            else:
                                self.assertIn("no erase requested", result.stderr)
                        finally:
                            peer.terminate()
                finally:
                    os.close(slave)
                    os.close(master)


if __name__ == "__main__":
    unittest.main()
