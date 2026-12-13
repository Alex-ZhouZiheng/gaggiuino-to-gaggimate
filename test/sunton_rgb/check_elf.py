"""Check placement and direct dependencies of the linked S3 scanout ISR."""
import re
import subprocess
import sys
from pathlib import Path

from elftools.elf.elffile import ELFFile

objdump = Path.home() / ".platformio/packages/toolchain-xtensa-esp32s3/bin/xtensa-esp32s3-elf-objdump"


def check(path):
    with open(path, "rb") as stream:
        elf = ELFFile(stream)
        assert any(b"SuntonRGB frames=%u max_gap_us=%u incomplete=%u fifo_errors=%u recoveries=%u" in seg.data()
                   for seg in elf.iter_segments() if seg["p_type"] == "PT_LOAD"), "missing RGB diagnostics"
        symbols = {s.name: s for s in elf.get_section_by_name(".symtab").iter_symbols()}

        def address(name):
            return symbols[name]["st_value"]

        def section(name):
            return elf.get_section(symbols[name]["st_shndx"]).name

        for name in ("scan", "restart_lock", "original", "limited"):
            assert section(name).startswith(".dram"), name
        for name in ("restart_frame", "frame_end", "slice_write", "memspi_host_write_data_slicer",
                     "esp_timer_get_time", "xPortEnterCriticalTimeout", "vPortExitCritical"):
            assert section(name).startswith(".iram"), name
        assert address("esp_rom_delay_us") == 0x40000600
        iram = elf.get_section_by_name(section("frame_end"))
        code = iram.data()
        for name in ("frame_end", "restart_frame", "slice_write"):
            start = address(name)
            end = start + symbols[name]["st_size"]
            asm = subprocess.check_output([objdump, "-d", f"--start-address={start}", f"--stop-address={end}", path],
                                          text=True)
            literals = {}
            for line in asm.splitlines():
                load = re.search(r"\bl32r\s+(a\d+),\s*([0-9a-f]+)", line)
                if load:
                    offset = int(load[2], 16) - iram["sh_addr"]
                    assert 0 <= offset <= len(code) - 4, line
                    value = int.from_bytes(code[offset:offset+4], "little")
                    assert not (0x3C000000 <= value < 0x3E000000 or 0x42000000 <= value < 0x44000000), line
                    literals[load[1]] = value
                direct = re.search(r"\bcall\d+\s+([0-9a-f]+)", line)
                if direct:
                    assert 0x40370000 <= int(direct[1], 16) < 0x403E0000, line
                indirect = re.search(r"\bcallx\d+\s+(a\d+)", line)
                if indirect and name != "slice_write":
                    assert literals.get(indirect[1]) == address("esp_rom_delay_us"), line
        print(f"PASS {path}: ISR placement, literals and first-level calls")


for binary in sys.argv[1:] or [f".pio/build/{env}/firmware.elf" for env in
                             ("display-sunton8048", "display-sunton8048-gaggiuino")]:
    check(binary)
