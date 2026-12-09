"""Offline image verification only; never opens a probe or programs hardware."""
import hashlib
import json
import struct
from pathlib import Path

root = Path(__file__).resolve().parent
image = {}
base = 0
eof = False
for line in (root / "LeftWheel_B_Continuous.hex").read_text().splitlines():
    assert line.startswith(":"), "Invalid Intel HEX line"
    record = bytes.fromhex(line[1:])
    assert len(record) == record[0] + 5 and sum(record) % 256 == 0, "Bad HEX checksum"
    assert not eof, "Record after EOF"
    length, kind = record[0], record[3]
    offset = int.from_bytes(record[1:3], "big")
    payload = record[4:4 + length]
    if kind == 0:
        for index, value in enumerate(payload):
            address = base + offset + index
            assert address not in image, "Overlapping HEX records"
            assert 0x08000000 <= address < 0x0800F800, "Image touches reserved pages"
            image[address] = value
    elif kind == 4:
        assert length == 2
        base = int.from_bytes(payload, "big") << 16
    elif kind == 1:
        assert length == 0
        eof = True
    else:
        assert kind == 5 and length == 4, "Unexpected HEX record type"
assert eof and image
binary = (root / "LeftWheel_B_Continuous.bin").read_bytes()
assert min(image) == 0x08000000
assert max(image) + 1 == 0x08000000 + len(binary)
assert all(binary[address - 0x08000000] == value for address, value in image.items())
stack, reset = struct.unpack_from("<II", binary)
systick = struct.unpack_from("<I", binary, 15 * 4)[0]
assert stack == 0x20005000 and stack % 8 == 0, "Bad initial stack"
for handler in (reset, systick):
    assert handler & 1, "Handler must be Thumb code"
    assert 0x08000000 <= (handler & ~1) < 0x08000000 + len(binary)
elf = (root / "LeftWheel_B_Continuous.elf").read_bytes()
assert elf[:7] == b"\x7fELF\x01\x01\x01", "Not little-endian ELF32"
assert struct.unpack_from("<H", elf, 18)[0] == 40, "Not an ARM image"
assert struct.unpack_from("<I", elf, 24)[0] == reset, "ELF/HEX reset mismatch"
hex_sha = hashlib.sha256((root / "LeftWheel_B_Continuous.hex").read_bytes()).hexdigest()
bin_sha = hashlib.sha256(binary).hexdigest()
flash_script = (root / "01_flash_left_B.cmd").read_text()
assert hex_sha in flash_script and bin_sha in flash_script, "Flash hashes are stale"
assert "0x560" in flash_script and len(binary) == 0x560, "Readback size is stale"
original_sha = hashlib.sha256((root / "Car_V23_Race_PA12.hex").read_bytes()).hexdigest()
assert original_sha == "a5a0a0f8ce21d7acdc743fca98d21a037cbab70cbde35051b9da3d6847182fd4"
report = {
    "offline_image_checks": "PASS",
    "target": "STM32F103C8T6 Cortex-M3",
    "physical_left_motor_connection": "D157B B",
    "output": "PB8=low, PB9=10kHz/35% PWM, PB6=PB7=low",
    "start_delay_ms": 3000,
    "stop_button": "PA15 active low; latched until reset",
    "binary_bytes": len(binary),
    "flash_start": hex(min(image)),
    "flash_end_inclusive": hex(max(image)),
    "reserved_calibration_start": "0x0800f800",
    "initial_stack": hex(stack),
    "reset_vector": hex(reset),
    "systick_vector": hex(systick),
    "hex_sha256": hex_sha,
    "binary_sha256": bin_sha,
    "hardware_flashed_by_this_task": False,
    "hardware_motor_test": "Not performed",
}
(root / "verification.json").write_text(json.dumps(report, indent=2) + "\n")
print(json.dumps(report, indent=2))
