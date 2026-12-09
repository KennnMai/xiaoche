"""Verify HEX checksums, ELF load bytes, vectors, flash bounds, and binary export."""
import hashlib
import json
import pathlib
import re
import struct

ROOT = pathlib.Path(__file__).resolve().parent
FLASH = 0x08000000
LIMIT = FLASH + 0xF800


def require(condition, message):
    if not condition:
        raise RuntimeError(message)


def sha(data):
    return hashlib.sha256(data).hexdigest()


def main():
    hex_file = ROOT / "Car_V23_PA12_PWMFix.hex"
    elf_file = ROOT / "Car_V23_PA12_PWMFix.elf"
    bin_file = ROOT / "Car_V23_PA12_PWMFix.bin"
    memory, upper, eof = {}, 0, False
    for line in hex_file.read_text(encoding="ascii").splitlines():
        require(line.startswith(":"), "Invalid HEX line")
        record = bytes.fromhex(line[1:])
        require(not eof, "HEX data after EOF")
        require(sum(record) % 256 == 0 and len(record) == record[0] + 5,
                "HEX checksum/record length failure")
        count, lo, kind, payload = record[0], int.from_bytes(record[1:3], "big"), record[3], record[4:-1]
        if kind == 0:
            for offset, byte in enumerate(payload):
                address = upper + lo + offset
                require(FLASH <= address < LIMIT, "Image overlaps calibration pages or non-flash memory")
                require(address not in memory, "Overlapping HEX records")
                memory[address] = byte
        elif kind == 1:
            require(count == 0, "Invalid EOF")
            eof = True
        elif kind == 4:
            require(count == 2, "Invalid extended address")
            upper = int.from_bytes(payload, "big") << 16
        elif kind == 5:
            require(count == 4, "Invalid entry-point record")
        else:
            raise RuntimeError(f"Unsupported HEX record type {kind}")
    require(eof and min(memory) == FLASH, "Incomplete HEX image")
    image = bytes(memory.get(a, 0xFF) for a in range(FLASH, max(memory) + 1))
    require(image == bin_file.read_bytes(), "HEX/BIN mismatch")
    require(b"V2.3 CAR PA12 PWMFIX " in image, "PWMFIX firmware identifier missing")

    elf = elf_file.read_bytes()
    header = struct.unpack_from("<16sHHIIIIIHHHHHH", elf)
    require(header[0][:7] == b"\x7fELF\x01\x01\x01" and header[2] == 40, "Not an ARM ELF32 image")
    phoff, shoff, phsize, phnum, shsize, shnum = header[5], header[6], header[9], header[10], header[11], header[12]
    sections = [struct.unpack_from("<10I", elf, shoff + i * shsize) for i in range(shnum)]
    symbols = {}
    for section in sections:
        if section[1] != 2:
            continue
        strings = sections[section[6]]
        names = elf[strings[4]:strings[4] + strings[5]]
        for offset in range(section[4], section[4] + section[5], section[9]):
            name, value, _, _, _, index = struct.unpack_from("<IIIBBH", elf, offset)
            if name and index:
                end = names.index(b"\0", name)
                # GCC on Windows may encode local source-path symbols in GBK.
                # Firmware function/linker symbols used below remain ASCII.
                symbols[names[name:end].decode("utf-8", errors="replace")] = value
    checked_bytes = 0
    for i in range(phnum):
        kind, offset, _, physical, size, _, _, _ = struct.unpack_from("<8I", elf, phoff + i * phsize)
        if kind == 1 and size and FLASH <= physical < LIMIT:
            require(physical + size <= LIMIT, "ELF load section overlaps calibration")
            require(elf[offset:offset + size] == image[physical - FLASH:physical - FLASH + size],
                    "ELF load bytes do not match HEX")
            checked_bytes += size
    require(checked_bytes > 0, "No ELF flash load sections")

    startup = ROOT.joinpath("Source/Start/startup_stm32f10x_md.s").read_text(encoding="utf-8-sig")
    vector_source = startup.split("__Vectors       DCD", 1)[1].split("__Vectors_End", 1)[0]
    entries = ["__initial_sp"] + re.findall(r"\bDCD\s+(\w+)", vector_source)
    entries[0] = "_estack"
    require(len(entries) == 59, "Unexpected original vector count")
    for index, name in enumerate(entries):
        actual = struct.unpack_from("<I", image, index * 4)[0]
        expected = 0 if name == "0" else symbols[name]
        if index and name != "0":
            expected |= 1
        require(actual == expected, f"Interrupt vector {index} ({name}) mismatch")
    for name in ("SysTick_Handler", "EXTI3_IRQHandler", "EXTI4_IRQHandler", "EXTI15_10_IRQHandler", "USART1_IRQHandler"):
        require(symbols[name] != symbols["Default_Handler"], f"Application IRQ not linked: {name}")
    require(header[4] == symbols["Reset_Handler"], "ELF entry mismatch")
    require(symbols["_estack"] == 0x20005000 and symbols["_ebss"] <= 0x20004000,
            "RAM/4-KiB stack reservation invalid")
    board = ROOT.joinpath("Source/App/board.c").read_text(encoding="utf-8-sig")
    require(board.count("TIM4->EGR = TIM_EGR_UG;") == 1, "Unexpected TIM4 software updates")
    require(board.index("TIM4->EGR = TIM_EGR_UG;") < board.index("TIM4->CR1 |= TIM_CR1_CEN;"),
            "TIM4 update does not precede timer start")

    result = {
        "target": "STM32F103C8", "identifier": "V2.3 CAR PA12 PWMFIX",
        "compiler": "GNU Arm Embedded 10.2.1 20201103, Cortex-M3 Thumb, -Os, newlib-nano",
        "image_start": hex(FLASH), "image_end_exclusive": hex(FLASH + len(image)),
        "image_bytes": len(image), "calibration_pages_start": hex(LIMIT),
        "hex_sha256": sha(hex_file.read_bytes()), "bin_sha256": sha(image),
        "elf_sha256": sha(elf), "elf_flash_bytes_checked": checked_bytes,
        "vector_entries_verified": len(entries), "stack_reserved_bytes": 4096,
        "source_sha256": {p.relative_to(ROOT).as_posix(): sha(p.read_bytes())
                          for p in sorted(ROOT.joinpath("Source").rglob("*")) if p.is_file()},
        "gcc_support_sha256": {p.relative_to(ROOT).as_posix(): sha(p.read_bytes())
                               for p in sorted(ROOT.joinpath("GCC").rglob("*")) if p.is_file()},
        "hardware_tested": False,
    }
    ROOT.joinpath("build-manifest.json").write_text(json.dumps(result, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    print(f"PASS HEX/BIN/ELF agree: {len(image)} bytes at {hex(FLASH)}")
    print("PASS all 59 vector entries, real application IRQs, RAM/stack bounds")
    print("PASS calibration pages excluded; TIM4 UG occurs only before start")
    print("HEX SHA256 " + result["hex_sha256"])
    print("BIN SHA256 " + result["bin_sha256"])


if __name__ == "__main__":
    main()
