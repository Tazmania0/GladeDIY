"""Check migration-sensitive flash addresses, production flags, and UF2 write ranges."""
import argparse
from pathlib import Path
import re
import struct
from native_attributes import verify_native_attributes
from gpio_config import verify_gpio_wiring
from firmware_identity import release_id, verify_firmware_identity

parser = argparse.ArgumentParser()
parser.add_argument("build", type=Path, help="sysbuild output directory")
parser.add_argument("--debug", action="store_true")
parser.add_argument("--awake", action="store_true", help="verify USB receiver-awake diagnostic")
parser.add_argument("--rtt", action="store_true", help="verify the alternative RTT debug profile")
parser.add_argument("--backend", choices=["oem", "mx1508"], default="oem")
parser.add_argument("--expected-version", help="release version required by the packager")
args = parser.parse_args()
bridge = args.backend == "mx1508"
assert not args.awake or (args.debug and not args.rtt), "--awake requires USB --debug"
assert not args.rtt or args.debug, "--rtt requires --debug"
zephyr = args.build / "nrf52" / "zephyr"

# These addresses preserve deployed bootloader, application NVS and Zigbee
# credentials. A successful compile alone would not catch a partition migration.
dts = (zephyr / "zephyr.dts").read_text()
expected = {
    "reserved_partition_0": (0x00000, 0x27000),
    "code_partition": (0x27000, 0xBD000),
    "storage_partition": (0xE4000, 0x8000),
    "zboss_nvram": (0xEC000, 0x4000),
    "zboss_product_config": (0xF0000, 0x1000),
    "boot_partition": (0xF4000, 0xC000),
}
for label, geometry in expected.items():
    node = re.search(rf"\b{label}:\s+partition@[0-9a-f]+\s*\{{(.*?)\}};", dts, re.S)
    assert node, f"Missing flash node {label}"
    reg = re.search(r"\breg\s*=\s*<\s*(0x[0-9a-f]+)\s+(0x[0-9a-f]+)\s*>;", node[1])
    assert reg and tuple(int(v, 16) for v in reg.groups()) == geometry, f"Incorrect {label} geometry"

config = (zephyr / ".config").read_text().splitlines()
# Validate resolved Kconfig values, rather than trusting the input fragments:
# dependencies/defaults can silently change which options make it into an image.
values = dict(line.split("=", 1) for line in config if line.startswith("CONFIG_") and "=" in line)
for symbol in ["ZIGBEE_ADD_ON", "PSA_CRYPTO", "NRF_SECURITY", "LTO",
               "ZIGBEE_PRO_CORE_BEHAVIOR_R22", "ZIGBEE_TIME_KTIMER", "SETTINGS_NVS", "GLADE_SUPPLY_VDD"]:
    assert values.get(f"CONFIG_{symbol}") == "y", f"Missing {symbol}"
assert values.get("CONFIG_PM_DEVICE") == "y", "External flash suspension needs device PM"
assert values.get("CONFIG_NORDIC_QSPI_NOR") == "y", "External flash must initialize before DPD"
qspi = re.search(r"\bqspi:\s+qspi@[0-9a-f]+\s*\{(.*?)\n\s*/\* node", dts, re.S)
assert qspi and 'status = "okay";' in qspi[1], "QSPI must initialize for explicit flash suspension"
assert "has-dpd;" in dts, "External flash needs deep power-down support"
for symbol in ["ZIGBEE", "PARTITION_MANAGER_ENABLED", "USB_DEVICE_STACK", "BT", "NVS_DATA_CRC"]:
    assert values.get(f"CONFIG_{symbol}") != "y", f"Unexpected {symbol}"
assert values["CONFIG_SETTINGS_NVS_SECTOR_COUNT"] == "8"
assert values["CONFIG_SETTINGS_NVS_SECTOR_SIZE_MULT"] == "1"
assert (values.get("CONFIG_GLADE_TEST_MODE") == "y") == args.debug
assert values.get("CONFIG_GLADE_NO_RADIO_DIAGNOSTIC") != "y", "GladeDIY release builds require Zigbee"
assert (values.get("CONFIG_LOG") == "y") == args.debug
assert values.get("CONFIG_GLADE_LONG_POLL_MS") == "5000"
assert values.get("CONFIG_GLADE_ACTIVE_POLL_MS") == "1000"
assert values.get("CONFIG_GLADE_INTERACTIVE_POLL_MS") == "60000"
assert values.get("CONFIG_GLADE_JOIN_POLL_MS") == "300000"
assert values.get("CONFIG_GLADE_TRIGGER_PULSE_MS") == "200"
assert values.get("CONFIG_GLADE_MOTOR_QUIET_MS") == "20000"
assert values.get("CONFIG_GLADE_SHARED_AA_SUPPLY") == "y"
tx_setting = re.search(r"^CONFIG_GLADE_TX_POWER_DBM=(-?\d+)$",
                       (Path(__file__).parents[1] / "prj.conf").read_text(), re.M)
assert tx_setting and values.get("CONFIG_GLADE_TX_POWER_DBM") == tx_setting[1]
override_setting = re.search(r"^CONFIG_GLADE_CONFIGURE_TX_POWER=([yn])$",
                             (Path(__file__).parents[1] / "prj.conf").read_text(), re.M)
assert override_setting and ((values.get("CONFIG_GLADE_CONFIGURE_TX_POWER") == "y") ==
                             (override_setting[1] == "y"))
boot_setting = re.search(r"^CONFIG_GLADE_OEM_BOOT_SPRAY=([yn])$",
                         (Path(__file__).parents[1] / "prj.conf").read_text(), re.M)
assert boot_setting and ((values.get("CONFIG_GLADE_OEM_BOOT_SPRAY") == "y") ==
                         (not bridge and boot_setting[1] == "y"))
assert (values.get("CONFIG_GLADE_MX1508") == "y") == bridge
assert (values.get("CONFIG_GLADE_OEM") == "y") != bridge
if bridge:
    motor_settings = (Path(__file__).parents[1] / "mx1508.conf").read_text()
    for symbol, expected_value in {"INITIAL_REVERSE_MS": 30, "FORWARD_MS": 350, "BRAKE_MS": 1250,
                                   "REVERSE_MS": 200, "DIRECTION_DEADTIME_MS": 10, "MOTOR_MIN_MV": 2000}.items():
        configured = re.search(rf"^CONFIG_GLADE_{symbol}=(\d+)$", motor_settings, re.M)
        if configured:
            expected_value = int(configured[1])
        assert values.get("CONFIG_GLADE_" + symbol) == str(expected_value)
print(f"PASS: {args.backend} backend and boot-accounting configuration")
offset_setting = re.search(r"^CONFIG_GLADE_AA_VOLTAGE_OFFSET_MV=(\d+)$",
                         (Path(__file__).parents[1] / "prj.conf").read_text(), re.M)
assert offset_setting and values.get("CONFIG_GLADE_AA_VOLTAGE_OFFSET_MV") == offset_setting[1]
assert (values.get("CONFIG_GLADE_MAC_DIAGNOSTICS") == "y") == (args.debug and not args.rtt)
trigger_pin, button_pin = verify_gpio_wiring(dts, bridge=bridge)
print(f"PASS: trigger P{trigger_pin[0]}.{trigger_pin[1]:02}, button P{button_pin[0]}.{button_pin[1]:02}, electrical flags and button PORT/SENSE interrupt")
assert "gl_motor:" not in dts, "No motor input is wired in the OEM-trigger profile"
assert values.get("CONFIG_ZIGBEE_DEV_REJOIN_TIMEOUT_MS") == "120000"
usb_debug = args.debug and not args.rtt
for symbol in ["USB_DEVICE_STACK_NEXT", "SERIAL", "CONSOLE", "BOARD_SERIAL_BACKEND_CDC_ACM",
               "CDC_ACM_SERIAL_INITIALIZE_AT_BOOT", "CDC_ACM_SERIAL_ENABLE_AT_BOOT", "LOG_BACKEND_UART"]:
    assert (values.get(f"CONFIG_{symbol}") == "y") == usb_debug, f"Incorrect {symbol} profile"
assert (values.get("CONFIG_LOG_BACKEND_RTT") == "y") == args.rtt
assert (values.get("CONFIG_USE_SEGGER_RTT") == "y") == args.rtt
assert (values.get("CONFIG_GLADE_AWAKE_DIAGNOSTIC") == "y") == args.awake
if usb_debug:
    assert values.get("CONFIG_LOG_PROCESS_THREAD_CUSTOM_PRIORITY") == "y"
    assert values.get("CONFIG_LOG_PROCESS_THREAD_PRIORITY") == "1"
    assert values.get("CONFIG_ASSERT") == "y"
    assert values.get("CONFIG_HW_STACK_PROTECTION") == "y"
    assert values.get("CONFIG_LOG_MODE_DEFERRED") == "y"
    usb = re.search(r"\busbd:\s+(?:\w+:\s+)*usbd@[0-9a-f]+\s*\{(.*?)\n\s*board_cdc_acm_uart:", dts, re.S)
    assert usb and 'status = "okay";' in usb[1], "USB controller must be enabled"
    assert 'compatible = "zephyr,cdc-acm-uart";' in dts

uf2 = (zephyr / "zephyr.uf2").read_bytes()
# Check every write range before release verification. A valid UF2 header/family
# does not by itself guarantee that the file avoids persistent/boot partitions.
assert len(uf2) and len(uf2) % 512 == 0
blocks = len(uf2) // 512
addresses = []
for index in range(blocks):
    block = uf2[index * 512:(index + 1) * 512]
    magic0, magic1, flags, address, size, number, total, family = struct.unpack_from("<8I", block)
    assert (magic0, magic1, struct.unpack_from("<I", block, 508)[0]) == (0x0A324655, 0x9E5D5157, 0x0AB16F30)
    assert number == index and total == blocks and size <= 476
    assert flags & 0x2000 and family == 0xADA52840
    assert 0x27000 <= address and address + size <= 0xE4000, "UF2 writes outside application region"
    addresses.append(address)
assert min(addresses) == 0x27000
attributes = verify_native_attributes(zephyr / "zephyr.elf")
flavor = "awake" if args.awake else "rtt" if args.rtt else "usb" if args.debug else "prod"
identity = release_id(Path(__file__).parents[1] / "src/firmware_info.h", args.backend,
                      flavor, args.expected_version)
# Version/backend/flavor and loaded section bytes must agree across UF2 and ELF.
# This also rejects old cached builds when package.ps1 is used without -Build.
verify_firmware_identity(zephyr / "zephyr.uf2", zephyr / "zephyr.elf", identity)
print(f"PASS: embedded release {identity}; UF2 payload matches compiled ELF")
print(f"PASS: {attributes} compiled native attributes use standard manufacturer sentinel")
print(f"PASS: flash layout, NVS geometry, R23/profile flags, {blocks} UF2 blocks confined to application region")
