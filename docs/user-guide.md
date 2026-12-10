# Glade Automatic Spray Zigbee retrofit user guide

GladeDIY adds local and Home Assistant control to a **Glade Automatic Spray Device** using a Seeed Studio XIAO nRF52840. The modified holder can spray on demand, run at a configurable interval, and estimate refill and battery levels. This guide covers **GladeDIY 1.0**, the first public firmware release, and the native Zigbee Home Automation (ZHA) integration. The paired device reports manufacturer **GladeDIY** and model **GL-NRF52840-INT**. [Glade Automatic Spray Device product page](https://glade.com/en-us/products/sprays/automatic/holder)

The **OEM profile**, which retains the original Glade board, has worked for several months in a real installation. Choose OEM production for that wiring. The **MX1508 profile** is available for bench evaluation while hardware acceptance is pending.

[What you need](#what-you-need) · [Hardware](#hardware) · [Flash the firmware](#flash-the-firmware) · [Pair with Home Assistant](#pair-with-home-assistant) · [Everyday controls](#everyday-controls) · [Refills and batteries](#refills-and-batteries) · [Power consumption](#power-consumption) · [Weekly scheduling](#weekly-scheduling) · [Troubleshooting](#troubleshooting)

## What you need

- A Glade Automatic Spray holder and a compatible refill. Keep the refill out until the dry test is complete.
- A XIAO nRF52840 with its UF2 bootloader, a data-capable USB cable, and the 1.0 firmware image matching the wiring.
- The original Glade control board for the **OEM** build, or an MX1508 motor driver for the **MX1508** build. Both use a momentary button input. Use two fresh alkaline AA cells for the documented battery-powered build.
- Home Assistant with a working ZHA coordinator for remote controls, refill telemetry, and calendar scheduling. The physical button and interval timer work locally.
- For a new retrofit, soldering tools and a multimeter to verify the board revision, ground, and continuity before applying power.

![Open Glade Automatic Spray holder showing the battery contacts, refill bay, and original timer selector](pics/Glade.jpg)

For the OEM build, set the original selector inside the holder to **9, 18, or 36 minutes**. **OFF prevents spraying.** Any of the three active positions works. The firmware inhibits the stock timer and uses the **Spray interval** set in Home Assistant. Turn off and fully depower the holder before opening it for wiring, battery changes, or refills. Keep the nozzle pointed away from your face, keep the unit away from children and pets, and follow the refill label for ventilation, heat, and handling. [Glade directions and aerosol safety](https://glade.com/en-us/products/sprays/automatic/holder)

## Hardware

### Original Glade board

The OEM retrofit keeps the Glade board and its motor driver. The XIAO holds the OEM button input low at idle to inhibit the built-in timer. To request a spray it releases the line for 200 ms with the default build, then pulls it low again. The pull-up is on the OEM board.

| XIAO pad | nRF GPIO | Connection |
| --- | --- | --- |
| D0 / A0 | P0.02 | OEM controller side of the button line, open-drain trigger |
| D1 / A1 | P0.03 | Momentary button input, active low to ground |
| 3V3 (standard) | Power | Nominal 3 V from the two-AA pack through a removable jumper |
| GND | Ground | Common XIAO and OEM ground |

![Annotated original Glade PCB with the cut point and separate button and trigger connections](pics/Glade-oem-pcb.jpg)

The pictured PCB is marked **Cocoon Large Auto Device Ver: 1.0**. Its annotation shows the trace cut between the button side (blue, P0.03) and the OEM controller side (green, P0.02). With power removed, verify that your board matches and identify both sides by continuity before following the annotation. After the cut, verify that the two sides are isolated and that the button side goes to ground when pressed. A separate momentary button from D1 to ground is also supported.

![XIAO nRF52840 and wiring installed in the Glade holder above its motor](pics/Glade-XIAO-NRF.jpg)

For better Zigbee reception, route the battery, motor, and signal wires away from the XIAO antenna. Avoid looping wires around the antenna or running them across it.

#### Shared AA supply and USB isolation

The two alkaline AA cells power both boards. Feed the OEM battery input from the pack and connect pack negative to OEM ground and XIAO GND. In the standard wiring, run a separate positive lead from the pack through a removable jumper directly to the XIAO **3V3** pad. The nominal 3 V from the two AAs feeds the 3.3 V rail directly. The prebuilt firmware uses a **0 mV** battery calibration for this wiring.

If you feed the XIAO through **VBAT** instead, put the removable jumper in that positive lead and rebuild with `CONFIG_GLADE_AA_VOLTAGE_OFFSET_MV=18` in `prj.conf`. The pack measured 2.112 V while the MCU rail measured 2.094 V on the tested board. The firmware adds that **18 mV** difference when estimating pack voltage from the MCU rail.

Before connecting USB, remove the XIAO AA jumper for either wiring option. This isolates the pack from USB power and prevents charging the alkaline cells through VBAT. Also remove the cells or open a separate disconnect in the OEM board’s positive lead. This leaves the motor unpowered during bootloader operation and the restart after flashing, when the XIAO cannot hold the OEM trigger low. Remove the refill for the dry test. Unplug USB before restoring the AA connections. Verify that each command produces one complete actuation on your holder. [XIAO power and battery charging details](https://wiki.seeedstudio.com/XIAO_BLE/#battery-charging-current)

### Direct motor drive with MX1508

Use the MX1508 build when an MX1508 H-bridge directly drives the motor. The default inputs are D0/P0.02 for IN1 and D2/P0.28 for IN2, with D1/P0.03 for the button. Follow the [MX1508 wiring and hardware acceptance guide](mx1508.md) for shared ground, motor power, input pull-downs, and bench checks. Hardware acceptance remains pending for this profile. Verify the direction, pause and return behavior on the actual mechanism without a refill before using it with aerosol.

## Flash the firmware

Use the matching file from the [1.0 UF2 bundle](../dist/glade-1.0-uf2.zip). The bundle includes per-file SHA-256 checksums. Production images are intended for normal battery use. USB debug images provide serial diagnostics for a powered bench.

| Installed hardware | Everyday battery use | USB diagnostics |
| --- | --- | --- |
| Original Glade control board | [OEM production UF2](../dist/1.0/glade-1.0-xiao-nrf52840-oem-prod.uf2) | [OEM USB debug UF2](../dist/1.0/glade-1.0-xiao-nrf52840-oem-usb-debug.uf2) |
| Direct MX1508 motor driver | [MX1508 production UF2](../dist/1.0/glade-1.0-xiao-nrf52840-mx1508-prod.uf2) | [MX1508 USB debug UF2](../dist/1.0/glade-1.0-xiao-nrf52840-mx1508-usb-debug.uf2) |

1. Remove the refill. Open the XIAO AA jumper and disconnect the motor supply or remove the AA cells. Then connect a USB data cable.
2. Press the **XIAO reset button** twice quickly. A removable UF2 drive should appear.
3. Copy the selected `.uf2` file to that drive. The XIAO restarts when copying finishes. Let a fresh install stay powered through its first settings save, normally about 20 seconds after startup.
4. Disconnect USB. For the OEM build, check that the original selector is at **9, 18, or 36 minutes** before restoring battery power. Close the holder and dry-test the mechanism with the physical button before fitting a refill.

If the UF2 drive fails to appear, try a known data cable and another USB port, then double-press reset again. [Seeed Studio XIAO reset and bootloader instructions](https://wiki.seeedstudio.com/XIAO_BLE/#faq)

Firmware installation uses USB UF2. To check the installed build, open **Manage Zigbee device → Endpoint 1 → Basic** in ZHA and read `sw_build_id` (`0x4000`).

## Pair with Home Assistant

1. Keep the holder near the coordinator or a reliable Zigbee router and leave the refill out.
2. In Home Assistant, go to **Settings → Connectivity → Zigbee → Add device**. In older versions, open **Zigbee Home Automation** under **Settings → Devices & services** to find **Add device**. [Home Assistant ZHA pairing instructions](https://www.home-assistant.io/integrations/zha/#adding-devices)
3. Power on the fresh controller while joining is open. If discovery needs to be restarted or the controller is paired elsewhere, hold the **retrofit spray button** for at least 10 seconds, then release it while joining is open. This clears only Zigbee pairing and starts a fresh attempt. Saved spray settings and counters stay in place.
4. Wait for ZHA to finish interviewing **GladeDIY / GL-NRF52840-INT**. Allow up to two minutes for a join attempt, then give entity discovery time to complete. These controls use native ZHA entities.
5. Open the device and turn **Automatic spraying** off during setup. Set your desired **Spray interval** and try **Manual spray** once with the holder empty. Check that the mechanism completes and returns to rest. A dry test can increase the estimated lifetime count.

The controller is a sleepy Zigbee end device. Normal idle polling is configured for five seconds, so commands and state changes can take a few seconds. The initial post-join fast polling gives ZHA a window to finish setup. Let a configuration attempt finish before starting a new one.

![Home Assistant ZHA device page showing the GladeDIY controls, refill estimates, and battery diagnostic](pics/ZigbeeeDevice.png)

Example device page with the Zigbee identifier redacted. Displayed values reflect that installation, including its configured interval.

## Everyday controls

### Physical button

The action is selected when you **release** the button.

| Time held | Action |
| --- | --- |
| Less than 3 seconds | Request one manual spray, including while automatic spraying is off. |
| 3 seconds to under 10 seconds | Toggle automatic spraying and save the new state. |
| 10 seconds or longer | Clear Zigbee pairing and start pairing again. Saved application settings and counts stay in place. |

### Home Assistant controls and sensors

| Entity | What it does |
| --- | --- |
| **Automatic spraying** | Enables or pauses the controller’s local interval timer. Factory default is on. |
| **Spray interval** | Sets 1–1,440 whole minutes between automatic sprays. Factory default is 60 minutes. |
| **Manual spray** | Requests a single spray and returns to off. A request during active operation may be coalesced or ignored. |
| **New can installed** | On arms refill registration. Off cancels it while pending. |
| **Sprays per can** | Sets the estimated refill capacity from 1 to 100,000 sprays. Factory default is 2,400. |
| **Estimated lifetime sprays** | Tracks estimated sprays across refills. |
| **Can registered** and **Can low** | Indicate whether a refill has been registered and whether its estimated remaining level is at or below 10%. |
| **Sprays used (est.)**, **Sprays remaining (est.)**, and **Can remaining (est.)** | Show the tracked refill’s usage, remaining count, and remaining percentage. Remaining values are unknown until a refill is registered. |
| **Time since estimated spray** | Shows whole minutes since the last estimated spray. The value is sampled about every 30 seconds, with possible additional Zigbee reporting delay. |
| **Battery** and **MCU supply voltage** | Show estimated AA battery level and the XIAO supply voltage. |
| **Storage fault** | Indicates a failure saving application settings or counters. |

A completed manual or automatic spray starts a fresh interval. Editing an active interval keeps elapsed time. After 50 minutes of a 60-minute cycle, changing it to 58 minutes leaves 8 minutes. If the shorter interval has already elapsed, automatic mode can request one spray immediately. Turning automatic spraying back on also requests one immediate spray if the last estimated spray is known and older than the selected interval. Otherwise the controller waits a full interval. Missed intervals do not accumulate. An accepted spray can finish after you switch automatic mode off.

Counts are based on completed actuator commands. A jam or an empty can can still produce a count. The OEM profile also records one assumed startup spray each boot, including when automatic spraying is off. The MX1508 profile performs optional boot positioning without counting it, and its spray age is unknown until a spray command completes.

## Refills and batteries

### Replace and register a refill

1. If a Home Assistant schedule controls the holder, pause its automation. Turn **Automatic spraying** off and let any in-progress cycle finish. Disconnect power before opening the holder. Replace the can with a compatible Glade Automatic Spray refill and orient the nozzle outward. Keep the nozzle pointed away from yourself as you restore power and close the holder. [Glade refill instructions](https://glade.com/en-us/products/sprays/automatic/holder)
2. Once Home Assistant can reach the holder, set **Sprays per can** if you use a capacity estimate other than the default 2,400.
3. Turn on **New can installed**, then start **Manual spray** or press the physical button briefly. The next newly started and completed spray registers the refill with **one** use and turns **New can installed** off. The lifetime count increments normally.
4. Restore the desired automatic setting. If a Home Assistant schedule controls the switch, restore the automation and apply the schedule’s current state.

Turn **New can installed** off to cancel an armed registration. Rebooting also cancels it. A spray already in progress when you arm the switch belongs to the previous refill. Keep automatic mode paused while registering if you want to choose the exact first spray. Recent settings and counts may wait about 20 seconds after motor activity to be saved, so leave the unit powered while saving finishes.

### Replace batteries and read the estimate

Turn **Automatic spraying** off and let any in-progress cycle finish. Open the holder with the nozzle pointed away from you, then remove the refill to reach the battery bay. Replace both AA cells together and follow the polarity markings. Let any startup motion finish before reinstalling the refill and closing the holder. Restore your preferred automatic setting. [Glade battery replacement instructions](https://glade.com/en-us/products/sprays/automatic/holder)

Battery percentage estimates the two alkaline AAs feeding the XIAO. Expect it to be unavailable on USB or when the XIAO rail exceeds 3.25 V. **MCU supply voltage** describes the XIAO’s rail and cannot measure an OEM battery pack on a separate supply. Battery readings refresh at boot, about hourly, and on USB power transitions.

## Power consumption

On the tested OEM Glade board, holding the original button input low to inhibit the built-in timer **added 16 µA to idle current**. Keeping the input low continuously uses about **11.5 mAh per 30 days** for that input alone. Total pack consumption also includes the OEM board’s baseline draw, the XIAO and its Zigbee radio, and motor operation. The production radio sleeps between polls. Switching automatic spraying off pauses scheduled motor use while the XIAO stays powered to receive Zigbee commands and hold the OEM input low.

The XIAO and Zigbee radio averaged roughly **50 µA** in bench captures, assuming a 10 Ω shunt. This is a ballpark estimate without metrological accuracy. [16-second scope capture](measurements/WAVE1.CSV) · [32-second scope capture](measurements/WAVE2.CSV)

![Home Assistant chart of the OEM Glade holder’s two-AA battery estimate, trending from about 76% to about 71%](pics/BatteryLife.png)

The discharge trace is from one **two-AA OEM Glade installation** running a **50-minute spray interval** during a daily **09:00 to 22:00** Home Assistant schedule. The voltage-derived battery estimate fell from about **76% to 71%** over roughly one month. The chart shows part of the discharge, so a full battery-set runtime remains unmeasured.

## Weekly scheduling

Use Home Assistant’s built-in **Schedule** helper to define the hours when automatic spraying is allowed. The firmware runs the spray interval locally.

1. Go to **Settings → Devices & services → Helpers → Create helper → Schedule** and add the desired time blocks. [Home Assistant Schedule helper](https://www.home-assistant.io/integrations/schedule/#configuration)
2. Create an automation triggered by schedule changes and Home Assistant startup. Include a trigger for the actual **Automatic spraying** entity returning from unavailable or unknown so the schedule can be reapplied after a disconnect.
3. Add a **Choose** action. If the schedule is on, turn **Automatic spraying** on. Otherwise, turn it off. If the device is unavailable on startup, the availability trigger can reapply the schedule later.
4. Run the automation once and check that the switch matches the current time block. The interval stays set on the device. Manual sprays remain available outside the scheduled hours.

During a Home Assistant or Zigbee outage, the holder continues using its last saved on/off state and interval. A missed schedule boundary takes effect only after Home Assistant can deliver the new state. For a dashboard, add the controls and refill sensors to a built-in **Entities** card, or use a **Gauge** card for the remaining percentage.

## Troubleshooting

| Symptom | What to check |
| --- | --- |
| The holder never appears in ZHA | Confirm the flashed build and power, bring the holder close to the coordinator, reopen **Add device**, then hold the physical retrofit button for at least 10 seconds and release. |
| The device joins but controls are missing | Let the interview finish, then check for disabled entities. Run **Reconfigure** once and let it finish. Reload ZHA if descriptions remain stale. Re-pair if discovery is still incomplete. |
| A command appears slow | Let the sleepy radio receive the command before retrying. Spray age and other sensors can lag the event due to sampling and reporting. |
| Counts increase but no fragrance comes out | Check refill seating and nozzle orientation. With power removed, check for blockage or a jam. For OEM, check that the stock selector is at **9, 18, or 36 minutes**. Dry-test motor movement and verify the backend and wiring. |
| MX1508 does not start a spray | Check battery voltage under load and confirm driver power and common ground. The default build skips starts if the MCU rail is below 2.0 V or a read fails. See the [MX1508 guide](mx1508.md). |
| Can remaining is unknown | Arm **New can installed**, then complete a newly started spray. The switch returns off when registration completes. |
| Spray occurs outside a schedule | Check the saved **Automatic spraying** state and the schedule automation’s history. Also consider manual spray, an active cycle finishing, and OEM actuation during startup. |
| Battery is blank or stale | Check whether USB is connected or the MCU is running from a separate supply. After restoring AA power, allow the next report to reach ZHA. |
| **Storage fault** remains on | Keep the unit powered and allow the one-minute retry. If it persists, capture logs before power-cycling. Recent settings and counts may still be in memory. |

For unresolved pairing or delivery issues, record the installed `sw_build_id`, hardware profile, symptom and time. Capture ZHA debug logs and, if already using a USB debug image, the matching serial log. [Native ZHA diagnostics](../integration/native/README.md#capture-a-configuration-failure) · [Home Assistant ZHA troubleshooting](https://www.home-assistant.io/integrations/zha/#troubleshooting)
