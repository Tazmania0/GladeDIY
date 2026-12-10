# Zigbee retrofit for the Glade Automatic Spray air freshener

This retrofit uses the battery-powered Glade Automatic Spray holder. [Official Glade product page](https://glade.com/en-us/products/sprays/automatic/holder)

Start with the [Glade Automatic Spray Zigbee retrofit user guide](docs/user-guide.md)
for illustrated hardware setup, firmware installation, Home Assistant pairing,
and everyday operation.

The GladeDIY source uses the [MIT License](LICENSE). The prebuilt firmware
includes SDK components covered by the [third-party firmware notices](THIRD_PARTY_NOTICES.txt).

The XIAO nRF52840 controls a Glade Automatic Spray holder and appears in Home
Assistant ZHA as **GladeDIY / GL-NRF52840-INT**. The firmware runs the spray
interval locally, and Home Assistant can apply a weekly schedule through the
native ZHA switch. The build uses Zigbee R23 add-on **1.4.0**, nRF Connect
SDK **3.4.0**, and the XIAO UF2 bootloader.

GladeDIY 1.0 is the first public release. The [UF2 bundle](dist/glade-1.0-uf2.zip)
contains production and USB debug images for both hardware profiles. The OEM
profile with the original Glade board has worked for several months in a real
installation. The MX1508 profile is available for bench evaluation while hardware
acceptance is pending. [MX1508 wiring and bench checks](docs/mx1508.md)

For source builds and current regression tests, see [Build and flash](#build-and-flash)
and [Validation](#validation). The prebuilt UF2 files require only the XIAO bootloader.

## Current hardware: two pins, OEM button inhibition

The OEM PCB remains installed and controls its own motor. Holding its manual-button
line LOW inhibits its internal timer. A released HIGH pulse followed by LOW requests
one spray. The firmware estimates usage from completed commands.
Keep the original Glade selector at **9, 18, or 36 minutes** while the OEM
retrofit is operating. **OFF prevents spraying.** The firmware still controls
the actual spray interval.

| XIAO notation | nRF notation | Function | Electrical behaviour |
| --- | --- | --- | --- |
| D0 / A0 | P0.02 | OEM manual-button line | Open-drain; sinks LOW at idle; releases to the OEM pull-up for 200 ms, then sinks LOW |
| D1 / A1 | P0.03 | New user push-button to GND | Active LOW with internal pull-up; debounced input |
| D2 and remaining external GPIOs | P0.28 and other pads | Unused by this hardware profile | No motor interrupt or detector configured |

### Configuring the GPIOs

Edit these four defaults in `glade-pins.h`, then rebuild with the normal
`scripts/build.ps1` command (or add `-DebugBuild` for USB logging):

```c
#define GLADE_TRIGGER_PORT 0
#define GLADE_TRIGGER_PIN 2
#define GLADE_BUTTON_PORT 0
#define GLADE_BUTTON_PIN 3
```

These are nRF port/pin numbers, not the XIAO D/A pad labels. For example,
P0.28 is port 0, pin 28. Select exposed pins not used by another board peripheral.
Port 0 supports pins 0–31 and port 1 supports pins 0–15; the two signals must
use different GPIOs. Invalid values fail preprocessing. The button's low-power
PORT/SENSE interrupt mask follows the selected port/pin automatically.
Trigger open-drain/active-HIGH and button active-LOW/pull-up behavior stay fixed.
These are build-time wiring settings, not Zigbee or runtime settings.

P0.02 never actively drives HIGH: the **OEM IC pull-up supplies HIGH**. The logical
trigger is LOW -> released HIGH -> LOW. GPIO starts at LOW when the application
initializes, including when automatic spraying is OFF. Both short manual activity
and each automatic interval produce the same single pulse. While a pulse is active,
retries coalesce; they do not extend HIGH or count a second command. Accepted pulses
finish when settings change. Manual switch OFF acknowledges the momentary control;
it does not truncate an accepted pulse.

The default OEM trigger pulse is 200 ms. Set `CONFIG_GLADE_TRIGGER_PULSE_MS`
to adjust it from 20 to 2000 ms in a custom build. For a new holder or PCB
revision, dry-test one complete actuation per request before installing a refill. The optional debug LED indicates
the released trigger pulse, not pairing readiness.

### AA supply and USB programming

The production OEM build uses a shared two-AA alkaline pack. The positive lead
feeds the OEM battery input. In the standard wiring, a separate removable
jumper feeds the nominal 3 V from the pack directly into the XIAO 3V3 pad.
Both boards share pack ground. Open the XIAO jumper and remove the cells or
disconnect the OEM positive lead before connecting USB.
This isolates the alkaline pack and leaves the motor unpowered through the
bootloader and restart. Unplug USB before restoring battery power. For a
powered bench test, USB can feed the XIAO with the jumper open and the OEM board
can run from its AAs with a common ground. Keep the refill out on the bench.

Production enables `CONFIG_GLADE_SHARED_AA_SUPPLY` with a 0 mV correction
for the direct 3V3 supply. If the pack feeds the XIAO through VBAT, put the
removable jumper in that lead and rebuild with
`CONFIG_GLADE_AA_VOLTAGE_OFFSET_MV=18`. This adds the measured 18 mV difference
to the MCU rail reading for the pack estimate. Open the jumper before connecting
USB with either wiring option. The standard battery estimate is unavailable on
USB or above 3.25 V. The MCU supply voltage entity reports the raw rail reading.
Sampling occurs at boot, hourly, and on USB-power transitions. The
[user guide includes measured OEM idle overhead and an AA discharge trace](docs/user-guide.md#power-consumption).

## Control behaviour

Factory default is automatic spraying ON every **60 minutes**. Interval supports
**1-1440 whole minutes**. Interval, ON/OFF, estimated lifetime count, can capacity and
can tracking are persisted. Last settings remain active during network loss.
Explicit OFF stays OFF; the physical button can re-enable automatic operation.

A full interval is waited after boot and completed trigger activity. Interval
edits keep elapsed time from that cycle's start (or the most recent enable).
Shortening below the elapsed time requests one spray while automatic mode is ON.
When OFF changes to ON, one immediate spray is requested only if the
known time since the last estimated spray strictly exceeds the new interval.
Otherwise a full interval is waited, including when age is unknown. A pending
pulse is completed without a second request. There are no multiple catch-up
sprays. Identical settings writes do not
restart the interval. Settings changes do not truncate an already accepted pulse.

Physical controls act on release:

- Less than 3 seconds: one manual spray command, even with automatic spraying OFF.
- 3 to less than 10 seconds: toggle and persist automatic ON/OFF.
- At least 10 seconds: reset Zigbee pairing and start a fresh pairing attempt;
  application settings and counters stay saved. This is not the board reset button.

Pairing holds do not generate a spray command. A toggle hold follows the same
overdue-on-enable policy as HA. Button edges are debounced before the
controller queue. After an overflow, stale edges are discarded and the current held
press is suppressed to avoid interpreting old edges as a fresh short press.

## Estimated metrics, without motor feedback

A successful GPIO HIGH -> LOW command increments estimated lifetime count once and
increments can usage when a can is registered. The firmware has **no confirmation
that the motor ran or spray was released**. Counts, remaining quantity and percentage
are estimates based on issued commands plus one assumed OEM startup spray per
boot. A failed GPIO transition is not counted. Application flash writes are deferred
during a pending/active trigger and for **20 seconds after the falling trigger edge**
or assumed startup spray (`CONFIG_GLADE_MOTOR_QUIET_MS=20000`). The OEM motor has
no feedback input, so this is a conservative timed window. Counters, settings and
can changes accepted during that window are combined into one save afterward.
Failed deferred saves keep RAM state, report Storage fault, and retry after one minute.
Outside that window, settings/can writes still require a successful save before ACK.
Power loss before the deferred save can discard those recent changes and counts.
The guard covers application NVS; Zigbee SDK credential/reporting NVRAM writes
remain independent and can still occur during a motor cycle.

`CONFIG_GLADE_OEM_BOOT_SPRAY=y` accounts for one assumed spray after successful
controller startup, including with saved automatic OFF. It adds to lifetime and
registered-can usage, sets the last-estimated-spray time to startup, and waits a
full interval. Its counter save waits for the 20-second motor window. It emits
**no GPIO pulse** and does not enable automatic mode.
The MX1508 build disables this estimate. A custom OEM build can set it to `n`
if the original board has no startup spray.

New can installed stays ON while a replacement is pending. Turning it OFF cancels
the request. The next manual or automatic spray resets can usage and registers
one use for that spray, preserves the lifetime count apart from its normal
increment, and returns the switch OFF. Arming/cancelling writes no application
flash. The completed replacement and spray count share the existing 20-second
motor holdoff before persistence. A reboot cancels any pending replacement.
ON and OFF transport retries are deduplicated independently of manual spray
retries. Capacity defaults to 2400 and supports 1-100000. Before registration,
can remaining/percentage remain unknown, including while the first registration
is pending. Time since estimated spray starts from
the startup estimate; with boot accounting disabled, it remains unknown after
reboot until a completed trigger command. Can low is at 10% or below.

## Native Zigbee endpoints

| Endpoint | Native entities |
| --- | --- |
| 1 | Automatic spraying; Spray interval; Estimated lifetime sprays; Can registered; estimated two-AA battery |
| 2 | Manual spray; Sprays per can; Sprays used (est.); Can low |
| 3 | New can installed; Sprays remaining (est.); Storage fault |
| 4 | Can remaining (est.) (%) |
| 5 | MCU supply voltage (V) |
| 6 | Time since estimated spray (whole minutes) |

Standard Basic, Power Configuration, Binary Output/Input and Analog Output/Input
clusters carry descriptions, units, limits, resolution and reporting metadata.
Endpoint layout/model remain unchanged from the preceding native build. Refresh
metadata/reload ZHA to see the new descriptions; re-pair only for stale/incomplete
discovery or when changing receiver capability from the awake diagnostic.

Home Assistant applies calendar scheduling through its built-in Schedule helper.
During an outage, the last saved ON/OFF and interval
remain; gateway calendar restrictions cannot be enforced independently by this device.
See the [weekly scheduling instructions](docs/user-guide.md#weekly-scheduling).

## Zigbee polling and USB diagnostics

The default build uses the SDK-selected transmit power. To set an explicit
transmit power in a custom build, enable `CONFIG_GLADE_CONFIGURE_TX_POWER` and
set `CONFIG_GLADE_TX_POWER_DBM`. USB debug logs show requested power and driver
readback during setup and after joining. Readback reflects the driver setting.

Production and regular USB debug both use a sleepy radio (`rx_idle=0`) and a
**5000 ms idle poll**. The USB debug image enables USB CDC logging for bench
diagnostics.

Each successful join opens an initial **300000 ms (five-minute) fast-poll window**.
Reads, reporting configuration and writes preserve that initial window, then extend
a finite 60000 ms interaction window when needed. The initial window is not shortened
by a later read. During this window the long-poll setting and keepalive are set to
**1000 ms**, because SDK turbo polling is adaptive and can otherwise slow back to
5000 ms before the window expires. Expiry restores both to **5000 ms**; the
30-second heartbeat also restores them if scheduling the expiry alarm failed.
The receiver remains sleepy. This bounded active setting applies to both
production and USB-debug, and does not keep the radio permanently receiving.
Actual poll cadence can differ from the requested setting.

The saved receiver policy is reapplied at SDK lifecycle boundaries. Join attempts
have a two-minute budget, and background rejoin attempts back off and stop after
two hours. A joined device can still have an incomplete ZHA interview.

Useful USB lines:

- `Receiver policy: restored=... selected=0 actual=0`
- `Network: ... parent=... awake=0`
- `Polling actual: long=...` (about 1013 ms during the initial window is normal)
- `Incoming ZCL:` and `Native write:` status
- `Health:` includes actual receiver snapshot and fast-poll time remaining
- `ZCL traffic:` read/reporting-config/write counts and age of the last incoming frame
- `MAC:` passive transmit, legacy Data Request poll, ACK/pending, and failure counters
- `Initial/interaction fast-poll window ended; idle poll 5000 ms`
- `OEM button line released HIGH` / `held LOW` and estimated command count

Sleep-ready events alone are normal and are not proof of a failed interview. If the
process stalls, collect the complete HA debug log and matching USB trace to distinguish
NWK_NO_ROUTE (205), response timeouts, attribute status failures, and frontend errors.

## Build and flash

By default, the SDK, toolchain, and nRF Util data are stored under
`.sdk-nrf/` inside this checkout. The wrappers use the R23 v1.4.0 workspace and
nRF Connect SDK 3.4.0. On Windows, run:

```powershell
powershell -File scripts/setup-sdk.ps1
powershell -File scripts/build.ps1 -DebugBuild
```

To reuse an existing installation, pass `-Workspace`, `-ToolchainInstallDir`, and
`-NrfUtil` to the scripts. Set `NRFUTIL_HOME` if you also want to reuse an
existing nRF Util command store. [Nordic nRF Util environment settings](https://docs.nordicsemi.com/r/bundle/nrfutil/page/guides/environment_variables.html/environment-variables-affecting-all-commands)

Primary USB-debug UF2: `build-r23-debug/nrf52/zephyr/zephyr.uf2`.
Production (USB/logging disabled): `scripts/build.ps1`, output
`build-r23/nrf52/zephyr/zephyr.uf2`. The separate `-DebugBuild -AwakeDiagnostic`
profile is diagnostic only and unsuitable for battery operation.

Enter the existing UF2 bootloader using the board reset procedure and copy the UF2.
App-only UF2 does not erase the bootloader, application settings or Zigbee credentials.
A D1 long hold clears only Zigbee pairing credentials. No settings format migration
is added: the existing distinct interval settings key and CRC record remain.

Flash boundaries remain: application **0x27000-0xe4000**, app NVS
**0xe4000-0xec000**, ZBOSS NVRAM **0xec000-0xf0000**, production config
**0xf0000-0xf1000**, bootloader **0xf4000**. Verification checks compiled standard
attribute tables, profiles, open-drain GPIO and all UF2 blocks against these boundaries.

## Validation

Host checks cover interval timing, OFF, no catch-up, persistence, action deduplication,
trigger retry coalescing, pulse completion across configuration changes, one command
count per successful falling transition, and finite polling-window expiry. Native
ZHA tests use the actual installed ZHA/zigpy APIs without a Glade quirk.
Regression checks cover physical OFF during a native interval write, deferred
saves during motor activity, storage retries, and reconnect with stale network
membership. Individual native settings are updated under the controller lock.

For a fresh copy on Windows, install Python 3.14 and build the OEM production
image first so the compiled-attribute tests have an ELF to inspect.

```powershell
py -3.14 -m venv .test-tools/zha-env
& .test-tools/zha-env/Scripts/python.exe -m pip install -r integration/native/requirements-test.txt
& .test-tools/zha-env/Scripts/python.exe -m pip install --target .test-tools ziglang==0.13.0
powershell -File scripts/build.ps1
powershell -File scripts/test.ps1
& .test-tools/zha-env/Scripts/python.exe -m pytest -q
```

For a new OEM installation, check one complete dry actuation per manual request,
then confirm the ZHA interview and controls. Use the battery supply with USB
disconnected for production current measurements.

## Firmware identification

The USB boot banner and Zigbee Basic metadata share `src/firmware_info.h`.
During Basic interview, the serialized metadata queue also reports:

| Endpoint 1 / Basic attribute | Value |
| --- | --- |
| Software build ID (`0x4000`) | `1.0-oem-prod`, `1.0-oem-usb`, `1.0-mx-prod`, or `1.0-mx-usb` |
| Date code (`0x0006`) | `20261202` (release date) |
| Application version (`0x0001`) | `81` (one-byte application revision) |
| Hardware version (`0x0003`) | `1` |

RTT and awake USB diagnostic builds have distinct build-ID suffixes.
Read these fields in ZHA's **Manage Zigbee device → endpoint 1 → Basic**.
The current ZHA device-panel Firmware line is populated through an OTA entity,
so Basic metadata alone does not add that line. OTA updating is not implemented.
Time since estimated spray is a sampled age: the device refreshes telemetry every
30 seconds and gateway reporting intervals can delay the displayed value further.
The number is not a running clock and cannot confirm motor movement. Immediate
spray with a roughly 30-second HA age lag is consistent with this reporting cadence.
Battery life takes priority over making that display tick every second. Firmware
identification adds no periodic radio-report timer; its reports are driven by
Basic reads during interview/management. Periodic SDK polling readback is compiled
into logging profiles only. Production retains five-second idle polling and the
existing progressive offline retry gaps and two-hour cutoff.
