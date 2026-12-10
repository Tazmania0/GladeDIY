# Native Home Assistant ZHA setup

GladeDIY 1.0 uses standard Zigbee clusters. ZHA discovers it as **GladeDIY / GL-NRF52840-INT** and exposes its controls and sensors directly. The [user guide](../../docs/user-guide.md) covers pairing, operation, scheduling, and batteries.

## Bench setup and discovery

1. Follow the [flashing procedure](../../docs/user-guide.md#flash-the-firmware) with the matching USB debug UF2. For motor testing, check the [OEM wiring](../../docs/user-guide.md#original-glade-board) or [MX1508 wiring](../../docs/mx1508.md) and leave the refill out.
2. Open **Add device** in ZHA, then hold the physical retrofit button for at least 10 seconds and release to clear pairing and start a fresh join. Saved spray settings and counts stay in place.
3. Allow the interview to finish. Both production and USB debug use a sleepy radio. Join attempts have a two-minute budget, and a successful join starts a five-minute fast-poll window before the normal five-second idle polling resumes.
4. If descriptions or controls remain missing, check disabled entities and run **Reconfigure** once. Reload ZHA if metadata is stale. After switching from an awake diagnostic image to a sleepy image, re-pair if the coordinator retains the former receiver capabilities.

## Device metadata

In **Manage Zigbee device → Endpoint 1 → Basic**, read these attributes to verify the installed firmware.

| Attribute | Value |
| --- | --- |
| Software build ID (0x4000) | 1.0-oem-prod, 1.0-oem-usb, 1.0-mx-prod, or 1.0-mx-usb |
| Date code (0x0006) | Release date in YYYYMMDD form |
| Application version (0x0001) | One-byte application revision |

Firmware installation uses USB UF2. The project includes no Zigbee OTA updater. Spray interval uses the native timer icon and Sprays per can uses the native counter icon. Spray age is sampled every 30 seconds in whole minutes. Zigbee reporting can add display delay. Count telemetry uses float32, so individual increments above 16,777,216 may be rounded in ZHA even though the locally stored count is exact.

## Capture a configuration failure

Enable ZHA debug logging, reproduce once, then disable it and attach the complete
download. If packet-level entries are missing, run this in Developer tools > Actions:

```yaml
action: logger.set_level
data:
  homeassistant.components.zha: debug
  zha: debug
  zigpy: debug
  zigpy_znp: debug
```

Collect matching USB Network, Receiver policy, Incoming ZCL, Native write, Health
ZCL traffic and MAC lines. The traffic counters and fast-poll remaining time separate
idle sleep from lost downlink or a stalled configuration queue. Joined/available
alone does not prove reporting or reads succeeded. Status 205 is a delivery error;
red configuration markers alone do not identify its cause.

USB debug requests faster polling during initial setup and brief interactions. Actual poll cadence can differ from the requested value. The receiver sleeps between polls. Check the timestamped logs from both sides during one failed request.

For an unavailable saved switch with `restored: true`, check current discovery
metadata. Native Binary Output requires a description. In **Manage Zigbee device**, select
endpoint 1, Binary Output 0x0010, attribute description (0x001c / decimal 28), Read.
Expected value is Automatic spraying. A failed read needs its response/error log.
