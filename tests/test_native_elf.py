"""Catch SDK descriptor bugs which the ZHA request simulator cannot expose."""
import importlib.util
from pathlib import Path
import pytest
import struct
ROOT = Path(__file__).parents[1]
spec = importlib.util.spec_from_file_location("native_attributes", ROOT / "scripts/native_attributes.py")
module = importlib.util.module_from_spec(spec)
spec.loader.exec_module(module)

def test_actual_compiled_standard_attribute_tables():
    # Run after a firmware build has finished. A linker rewriting this same ELF
    # concurrently can produce an incomplete-file failure unrelated to metadata.
    assert module.verify_native_attributes(ROOT / "build-r23/nrf52/zephyr/zephyr.elf") > 100

def test_icon_metadata_is_read_only_and_only_on_numbers():
    tables=module.attribute_tables((ROOT/'build-r23/nrf52/zephyr/zephyr.elf').read_bytes())
    for name in ('interval_attrs','capacity_attrs'):
        data=tables[name][1]
        fields=[struct.unpack_from('<HBBHI',data,i) for i in range(0,len(data),10)]
        app=next(record for record in fields if record[0]==0x100)
        assert app[1]==0x23 and not app[2]&0x02
    for name in ('total_attrs','used_attrs','remaining_attrs','percent_attrs','supply_attrs','age_attrs'):
        data=tables[name][1]
        assert all(struct.unpack_from('<H',data,i)[0]!=0x100 for i in range(0,len(data),10))

def test_wrong_attribute_sentinel_is_rejected(tmp_path):
    blob = bytearray((ROOT / "build-r23/nrf52/zephyr/zephyr.elf").read_bytes())
    start, data = module.attribute_tables(blob)["interval_attrs"]
    blob[start + 4:start + 6] = b"\0\0"  # Previous bug: cluster sentinel used for an attribute.
    bad = tmp_path / "bad.elf"
    bad.write_bytes(blob)
    with pytest.raises(AssertionError, match="standard attribute requires 0xffff"):
        module.verify_native_attributes(bad)
