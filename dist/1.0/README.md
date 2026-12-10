# OEM and MX1508 firmware 1.0

Use the image matching the hardware. The default OEM image uses the
open-drain button trigger on the original Glade board. The MX1508 image
directly drives the motor through two push-pull inputs on the MX1508 driver.
Both share the application, Zigbee identity/entities, settings record and flash
layout. Both expose native Home Assistant ZHA entities. The OEM profile has
worked for several months in a real installation. MX1508 hardware acceptance
is pending, so use that profile for bench evaluation.

For the OEM image, set the original Glade selector to **9, 18, or 36 minutes**
before restoring battery power. **OFF prevents spraying.** The firmware controls
the actual spray interval. The prebuilt images use a 0 mV battery calibration
for a two-AA pack feeding the XIAO 3V3 rail directly. For a pack wired to the
XIAO VBAT input, rebuild with `CONFIG_GLADE_AA_VOLTAGE_OFFSET_MV=18` and keep the
pack disconnected from VBAT whenever USB is connected.

## Ready-to-flash files

`scripts/package.ps1 -Build` builds, verifies, and places four UF2 files in
`dist/1.0/`, alongside this guide, the SDK lock, build configurations,
and `SHA256SUMS.txt`. The script also refreshes the ZIP bundle and its checksum.
Without `-Build`, it packages existing builds only when
their embedded release/backend/flavor IDs match the requested release. UF2
programmed section bytes must also match the compiled ELF; stale or mixed
artifacts are rejected before any packaged files are replaced.
The filenames contain `oem` or `mx1508`, and `prod` or `usb-debug`.
Software build IDs are `1.0-oem-prod`, `1.0-oem-usb`, `1.0-mx-prod`, and
`1.0-mx-usb`.

Remove the refill and disconnect the AA pack from both the XIAO and the motor
circuit before connecting USB. Double-press the XIAO reset button to open the
UF2 bootloader drive, then copy the selected UF2 onto it. The MCU restarts
after copying. The UF2 writes only the application partition.
Production builds have USB/logging disabled. USB debug builds provide the
existing USB serial diagnostics and are intended for a powered bench.

## MX1508 wiring and power

| Signal | nRF GPIO | XIAO pad |
| --- | --- | --- |
| IN1 | P0.02 | D0/A0 |
| IN2 | P0.28 | D2/A2 |
| Manual button to GND | P0.03 | D1/A1 |

Connect MCU, driver and battery grounds together. Power the MX1508 motor supply
from the appropriate shared battery, not through a GPIO or the MCU regulator.
Verify that the module accepts the MCU's logic levels. Fit an external pull-down
(for example 10 kΩ) from **each** input to GND: software cannot set GPIO levels
while the MCU is reset or running its UF2 bootloader. Retain the physical manual
button; its short/long-press functions are unchanged.

The [MX1508 manufacturer datasheet](https://uelectronics.com/wp-content/uploads/2018/04/MX1508_Datasheet.pdf)
specifies `10` forward, `01` reverse, `00` coast, and `11` brake. Verify these
states on the actual module and swap motor leads if needed. Active braking
does **not** provide static holding torque: bench-check whether the mechanism
keeps the aerosol valve pressed throughout the pause.

## Build-time settings

Pins live in `glade-pins.h`. IN1 uses `GLADE_TRIGGER_PORT/PIN`; IN2 uses
`GLADE_MOTOR_IN2_PORT/PIN`. Both must be distinct pins on the **same GPIO port**
and must not conflict with the button or other peripherals. MX1508 uses
`mx1508.overlay` to select push-pull drive; OEM remains open-drain.

Edit `mx1508.conf` for independent durations and the battery cutoff:

| Kconfig setting (prefix `CONFIG_GLADE_`) | Default |
| --- | --- |
| `INITIAL_REVERSE_MS` | 30 ms; 0 disables boot positioning |
| `FORWARD_MS` | 350 ms |
| `BRAKE_MS` | 1250 ms |
| `REVERSE_MS` | 200 ms |
| `DIRECTION_DEADTIME_MS` | 10 ms |
| `MOTOR_MIN_MV` | 2000 mV |

After initializing LOW/LOW, boot positioning reverses once and stops. Requests
during positioning are ignored. Normal sprays use 10 ms LOW/LOW, forward,
brake, 10 ms LOW/LOW, reverse, then LOW/LOW. The leading coast interval also
protects a forward request immediately following the boot reverse pulse.
There is no positioning pulse before subsequent sprays.

The MCU rail is measured immediately before positioning and every new spray.
Below 2000 mV, or when measurement fails, the request is skipped. The cutoff
uses the raw MCU rail, without the AA reporting calibration offset. This is
a start check, not continuous motor-battery monitoring. The 2.0 V default and
all timings require bench validation under load; the MCU regulator drop and
motor starting current affect useful battery life. With USB connected, MCU VDD
may no longer track the battery: independently verify the motor supply during
USB debug testing. There is no voltage-feedback-based automatic retry.

## Completion and failures

Kernel timer callbacks advance the motor without waiting for Zigbee or the
controller thread. Phase and cutoff deadlines use the continuously running
nRF RTC directly, with absolute timer scheduling. They do not use the backdated
uptime seen inside Zephyr timeout callbacks. A delayed interrupt preserves each
remaining phase duration (including coast dead time), or aborts if the original
cycle budget has expired. Durations round up to whole RTC ticks. A separate timer enforces a total limit equal to the requested
phase durations plus **100 ms**, then forces LOW/LOW. Late phase servicing past
that limit also stops instead of replaying the remaining phases. These are
software timers and require working kernel interrupts; the existing hardware
watchdog remains the final MCU reset fallback. External pull-downs provide the
reset/bootloader idle levels.

GPIO errors, cancellation and timeout force LOW/LOW and do not increment
counters. A later requested cycle can retry after a fresh voltage check and
GPIO initialization. Failed automatic starts advance to the next full interval;
there is no immediate retry or queued second cycle. All sprays remain estimates:
there is no position, end-stop or motor-current feedback to detect a jam or an
empty can. A partial failed cycle might physically spray without being counted.

Only a completed spray updates the lifetime/can counters and spray age. Boot
positioning never counts, and the OEM assumed boot spray is disabled in MX1508
builds. New can installed remains arm/cancel; an arm received during an accepted
cycle applies to the following cycle. Application settings writes wait throughout
operation and for 20 seconds after completion/failure/positioning. Zigbee SDK
storage remains outside this application-only guard.

## Developer build commands

```powershell
.\scripts\build.ps1
.\scripts\build.ps1 -DebugBuild
.\scripts\build.ps1 -Backend MX1508
.\scripts\build.ps1 -Backend MX1508 -DebugBuild
.\scripts\package.ps1 -Build
```

MX1508 build directories append `-mx1508` to the corresponding OEM build directory.
Existing RTT and diagnostic flags still compose with the backend selector.

## Hardware acceptance — pending

Before normal use, test on the actual mechanism: output truth table/direction,
brake valve retention, each timing, boot positioning without a counted spray,
overlap rejection, manual and automatic activation, reset in each motor phase,
low-voltage startup and loaded behavior, and a full cycle with the radio
disconnected. First tests should use a controlled setup without an aerosol can.
No firmware test or successful build substitutes for these mechanical checks.
