"""Release packaging must reject old versions, mixed profiles and stale UF2s."""
import importlib.util
from pathlib import Path
import struct

import pytest

ROOT = Path(__file__).parents[1]
spec = importlib.util.spec_from_file_location('firmware_identity', ROOT / 'scripts/firmware_identity.py')
identity = importlib.util.module_from_spec(spec)
spec.loader.exec_module(identity)


def artifacts(tmp_path, build_id=b'0.6.20-mx-prod'):
    # Small but structurally valid ELF32/PT_LOAD/allocated-section and UF2 pair.
    # Synthetic inputs allow stale/corrupt cases without touching release images.
    payload = b'\0motor firmware\0' + build_id + b'\0'
    shoff = (0x100 + len(payload) + 3) & ~3
    elf = bytearray(shoff + 80)
    struct.pack_into('<16sHHIIIIIHHHHHH', elf, 0, b'\x7fELF\x01\x01',
                     2, 40, 1, 0x27001, 52, shoff, 0, 52, 32, 1, 40, 2, 0)
    struct.pack_into('<8I', elf, 52, 1, 0x100, 0x27000, 0x27000,
                     len(payload), len(payload), 5, 4)
    elf[0x100:0x100 + len(payload)] = payload
    struct.pack_into('<10I', elf, shoff + 40, 0, 1, 2, 0x27000, 0x100,
                     len(payload), 0, 0, 4, 0)
    uf2 = bytearray(512)
    struct.pack_into('<8I', uf2, 0, 0x0A324655, 0x9E5D5157, 0x2000,
                     0x27000, 256, 0, 1, 0xADA52840)
    uf2[32:32 + len(payload)] = payload
    struct.pack_into('<I', uf2, 508, 0x0AB16F30)
    elf_path, uf2_path = tmp_path / 'firmware.elf', tmp_path / 'firmware.uf2'
    elf_path.write_bytes(elf)
    uf2_path.write_bytes(uf2)
    return uf2_path, elf_path


@pytest.mark.parametrize('build_id', ['1.0-mx-prod', '1.0.1-mx-prod'])
def test_matching_compiled_release_is_accepted(tmp_path, build_id):
    uf2, elf = artifacts(tmp_path, build_id.encode())
    assert identity.verify_firmware_identity(uf2, elf, build_id) == build_id


@pytest.mark.parametrize('actual', [b'0.6.19-mx-prod', b'0.6.20-oem-prod',
                                    b'0.6.20-mx-usb', b'no release marker'])
def test_stale_release_or_wrong_profile_is_rejected(tmp_path, actual):
    uf2, elf = artifacts(tmp_path, actual)
    with pytest.raises(AssertionError, match='Stale or incorrect firmware'):
        identity.verify_firmware_identity(uf2, elf, '0.6.20-mx-prod')


def test_uf2_must_match_elf_even_with_the_correct_release_marker(tmp_path):
    uf2, elf = artifacts(tmp_path)
    blob = bytearray(uf2.read_bytes())
    blob[33] ^= 1
    uf2.write_bytes(blob)
    with pytest.raises(AssertionError, match='does not match compiled ELF'):
        identity.verify_firmware_identity(uf2, elf, '0.6.20-mx-prod')


def test_bumped_source_version_does_not_relabel_old_firmware(tmp_path):
    header = tmp_path / 'firmware_info.h'
    header.write_text('#define GL_FIRMWARE_VERSION "0.6.21"\n')
    expected = identity.release_id(header, 'mx1508', 'prod')
    assert expected == '0.6.21-mx-prod'
    uf2, elf = artifacts(tmp_path)
    with pytest.raises(AssertionError, match='expected 0.6.21-mx-prod'):
        identity.verify_firmware_identity(uf2, elf, expected)
    assert identity.release_id(header, 'oem', 'usb', '0.6.22') == '0.6.22-oem-usb'
