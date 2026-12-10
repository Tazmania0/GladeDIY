"""Validate real ARM ELF ZCL tables, not a simulated firmware metadata map."""
from pathlib import Path
import struct

TABLES = ("basic_attrs", "battery_attrs", "automatic_attrs", "interval_attrs", "capacity_attrs",
          "total_attrs", "used_attrs", "remaining_attrs", "percent_attrs", "supply_attrs", "age_attrs",
          "registered_attrs", "low_attrs", "fault_attrs", "manual_attrs", "reset_attrs")

def attribute_tables(blob):
    # Read the linked ARM artifact so ABI/layout mistakes cannot hide behind a
    # correct-looking source declaration or the host-side Zigbee simulation.
    assert blob[:6] == b"\x7fELF\x01\x01", "Expected 32-bit little-endian firmware ELF"
    off = struct.unpack_from("<I", blob, 32)[0]
    size, count = struct.unpack_from("<HH", blob, 46)
    sections = [struct.unpack_from("<10I", blob, off + i * size) for i in range(count)]
    result = {}
    for section in sections:
        if section[1] != 2:  # ELF symbol table
            continue
        string_section = sections[section[6]]
        # A symbol table links its own string table; do not assume a section
        # index or byte offset stays fixed between production/debug/LTO builds.
        strings = blob[string_section[4]:string_section[4] + string_section[5]]
        for pos in range(section[4], section[4] + section[5], section[9]):
            name, address, length, info, other, index = struct.unpack_from("<IIIBBH", blob, pos)
            symbol = strings[name:strings.find(b"\0", name)].decode()
            # LTO may append a private symbol suffix.
            symbol = symbol.split(".lto_priv.")[0]
            if symbol not in TABLES:
                continue
            data = sections[index]
            start = data[4] + address - data[3]
            result[symbol] = (start, blob[start:start + length])
    assert set(result) == set(TABLES), f"Missing compiled tables: {set(TABLES) - set(result)}"
    return result

def verify_native_attributes(elf):
    tables = attribute_tables(Path(elf).read_bytes())
    records = 0
    for name, (offset, data) in tables.items():
        # SDK zb_zcl_attr_t is packed: id:u16, type:u8, access:u8, manufacturer:u16, ptr:u32.
        assert data and len(data) % 10 == 0, f"Unexpected attribute ABI: {name}"
        for pos in range(0, len(data), 10):
            attr, dtype, access, manufacturer, pointer = struct.unpack_from("<HBBHI", data, pos)
            assert manufacturer == 0xffff, f"{name} attribute 0x{attr:04x}: standard attribute requires 0xffff, got 0x{manufacturer:04x}"
            assert not access & 0x20, f"Manufacturer-specific flag on native attribute {name}"
            if attr == 0xffff:
                assert pos == len(data) - 10 and dtype == access == pointer == 0, f"Invalid SDK table terminator: {name}"
                continue
            valid_ram = 0x20000000 <= pointer < 0x20040000
            # Writable attributes require RAM storage. Read-only metadata can
            # legitimately point at constants in application flash instead.
            valid_constant = not access & 0x02 and 0x27000 <= pointer < 0xe4000
            assert valid_ram or valid_constant, f"Invalid attribute storage pointer: {name}"
            records += 1
    return records
