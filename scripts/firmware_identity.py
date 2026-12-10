"""Check release provenance in the actual UF2 payload, and match it to its ELF."""
from pathlib import Path
import re
import struct

APPLICATION_START = 0x27000
# Only the application belongs in these UF2s; bootloader/settings/ZBOSS data
# occupy other partitions and must not be bundled into an ordinary update.
APPLICATION_END = 0xE4000
BUILD_ID = re.compile(rb"(?<![\d.])\d+\.\d+(?:\.\d+)?-(?:oem|mx)-(?:prod|usb|norad|awake|rtt)(?![a-z-])")


def release_id(header, backend, flavor, version=None):
    if version is None:
        match = re.search(r'^#define GL_FIRMWARE_VERSION "([^"]+)"',
                          Path(header).read_text(), re.M)
        assert match, "Missing source firmware version"
        version = match[1]
    return f"{version}-{'mx' if backend == 'mx1508' else 'oem'}-{flavor}"


def verify_firmware_identity(uf2, elf, expected):
    data = Path(uf2).read_bytes()
    assert data and len(data) % 512 == 0, "Invalid UF2 length"
    image = bytearray(APPLICATION_END - APPLICATION_START)
    # Track written bytes separately from their values: an absent zero byte is
    # not equivalent to a real UF2 payload that programs zero at that address.
    covered = bytearray(len(image))
    for offset in range(0, len(data), 512):
        magic0, magic1, flags, address, size, number, total, family = struct.unpack_from("<8I", data, offset)
        assert (magic0, magic1, struct.unpack_from("<I", data, offset + 508)[0]) == (0x0A324655, 0x9E5D5157, 0x0AB16F30), "Invalid UF2 magic"
        assert flags & 0x2000 and family == 0xADA52840, "Incorrect UF2 family"
        assert number == offset // 512 and total == len(data) // 512, "Incomplete UF2"
        assert 0 < size <= 476 and APPLICATION_START <= address < address + size <= APPLICATION_END, "Invalid UF2 payload range"
        start = address - APPLICATION_START
        assert not any(covered[start:start + size]), "Overlapping UF2 payloads"
        image[start:start + size] = data[offset + 32:offset + 32 + size]
        covered[start:start + size] = b"\1" * size

    blob = Path(elf).read_bytes()
    assert blob[:6] == b"\x7fELF\x01\x01", "Expected 32-bit little-endian firmware ELF"
    phoff = struct.unpack_from("<I", blob, 28)[0]
    stride, count = struct.unpack_from("<HH", blob, 42)
    segments = []
    # PT_LOAD maps runtime addresses to flash load addresses. Initialized RAM
    # data has a RAM VMA but is still stored in the application flash image.
    for index in range(count):
        kind, offset, vaddr, address, size, memsize, flags, align = struct.unpack_from("<8I", blob, phoff + index * stride)
        if kind != 1 or not size:
            continue
        assert APPLICATION_START <= address < address + size <= APPLICATION_END, "ELF load segment outside application"
        segments.append((offset, vaddr, address, size))
    assert segments, "No ELF application load segments"

    # Compare allocated section bytes, not inter-section padding: objcopy fills
    # those gaps with 0xff even when the ELF segment's file padding is zero.
    shoff = struct.unpack_from("<I", blob, 32)[0]
    stride, count = struct.unpack_from("<HH", blob, 46)
    checked = 0
    for index in range(count):
        name, kind, flags, vaddr, offset, size, link, info, align, entsize = struct.unpack_from("<10I", blob, shoff + index * stride)
        if not flags & 2 or kind == 8 or not size:  # SHF_ALLOC, excluding SHT_NOBITS
            continue
        mapping = [(address + vaddr - base) for _, base, address, length in segments
                   if base <= vaddr and vaddr + size <= base + length]
        assert len(mapping) == 1, "ELF allocated section has no unique load mapping"
        start = mapping[0] - APPLICATION_START
        assert all(covered[start:start + size]), "UF2 is missing ELF load bytes"
        assert image[start:start + size] == blob[offset:offset + size], "UF2 does not match compiled ELF"
        checked += 1
    assert checked, "No ELF allocated sections"
    # Inspect flash payload, excluding ELF debug strings and UF2 headers. An
    # old image renamed to this release must not pass because its filename fits.
    actual = {match.decode() for match in BUILD_ID.findall(image)}
    assert actual == {expected}, f"Stale or incorrect firmware: expected {expected}, found {sorted(actual)}; rebuild before packaging"
    return expected
