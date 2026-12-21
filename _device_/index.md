---
title: Shelly H&T Gen3
date-published: 2026-03-15
type: sensor
standard: eu, global
board: esp32
difficulty: 4
---

## Shelly H&T Gen3

![Product Image](product.png "Product Image")

Battery-powered WiFi temperature/humidity sensor with a segment E-Paper display (UC8119 controller).
Uses an ESP32-C3 with 8MB flash, a Sensirion SHT31 sensor, and a UltraChip UC8119
E-Paper segment display with 91 active segments, 10 digits and 13 icons.

*Requires custom ESPHome external components for the UC8119 display and Shelly H&T display layer.*

## GPIO Pinout

| GPIO | Function | Notes |
|--------|----------------|-----------------------------------------------|
| GPIO0 | Button | XTAL_32K_P, ext. pull-up, deep sleep wakeup |
| GPIO1 | I2C SDA | Shared bus (SHT31 + UC8119), ext. pull-up |
| GPIO2 | Power Rail ADC | Reads regulated 3.3V rail, not battery |
| GPIO3 | I2C SCL | 100kHz, external pull-up on FPC |
| GPIO4 | Battery ADC | Via voltage divider (÷3), GPIO18 enable |
| GPIO5 | Battery Presence | LOW=running on batteries, HIGH=running on USB |
| GPIO6 | UC8119 BUSY_N | LOW=busy, external pull-up on FPC |
| GPIO7 | UC8119 RESET_N | Active LOW, 10ms pulse |
| GPIO8 | USB Detect | HIGH=USB connected, LOW=battery |
| GPIO10 | UC8119 Enable | Display power gate, HIGH=on |
| GPIO18 | Batt Power En | Enables power-path for battery ADC |

## I2C Devices

| Device | Address | Function |
|--------|---------|--------------------------|
| SHT31 | 0x44 | Temperature & Humidity |
| UC8119 | 0x50 | E-Paper Segment Display |

## Serial Pinout (PCB Test Pads)

![UART Pinout](PCB_Pinout.png "UART Pinout")

The UART pads are bare test points on the PCB (no header installed).
Use pogo pins, test clips, or solder temporary wires for flashing.

| Pad | Function       |
|-----|----------------|
| 1   | NC             |
| 2   | RXD            |
| 3   | CHIP_EN        |
| 4   | GND            |
| 5   | TXD            |
| 6   | VCC 3V3        |
| 7   | BOOT / GPIO9   |

## Flashing

The device can be flashed in two ways:

- **OTA from the Shelly stock firmware** using the **ShellyOTA** script (recommended, no soldering).
- **UART** via the PCB test pads (needed for recovery or if OTA is not possible).

### OTA from Shelly Stock Firmware

Requirements:

- Stock firmware **2.0.1** (tested). Other versions are untested.
- Battery level of at least **35 %**, otherwise the update is refused.
- The ESPHome build must use the Shelly **stock partition table**, so the image fits the
  layout on the device. Save the CSV below as `csv/HTG3-stock.csv` next to your YAML.
  The `partitions` and `CONFIG_PARTITION_TABLE_OFFSET` lines are already set in `config.yaml`.
- `allow_partition_access: true` must be set in the `ota:` block (already set in the example configs).
  ESPHome needs it to update the bootloader over OTA later. It also allows OTA to overwrite the
  partition table, so keep `encryption:` on.

```csv
# Shelly H&T Gen3 stock partition table (read from the official 2.0.1 package, partition-table.bin at 0xf000).
# Only used so ESPHome builds against the same layout the device really has; the table in flash stays Shelly's.
# NOTE: the partition table is at 0xf000 here (Plug M Gen3: 0x10000), so use CONFIG_PARTITION_TABLE_OFFSET: "0xf000".
# Name,    Type, SubType, Offset,   Size,     Flags
otadata, data, ota, 0x11000, 0x2000,
nvs, data, nvs, 0x14000, 0xc000,
app_0, app, ota_0, 0x20000, 0x280000,
fs_0, data, spiffs, 0x2a0000, 0x100000,
app_1, app, ota_1, 0x3a0000, 0x280000,
fs_1, data, spiffs, 0x620000, 0x100000,
scratch, data, 0x80, 0x7e0000, 0x10000,
shelly, data, 0x88, 0x7f0000, 0x10000,
```

Build the firmware with `esphome compile` and upload the resulting OTA binary with
**ShellyOTA** (<https://github.com/oxynatOr/free-shelly-ota>).

> **Note:** The partition table of the device stays Shelly's. The CSV only makes ESPHome build
> against the same layout. The table sits at `0xf000` on this device (Plug M Gen3: `0x10000`).

After the first ESPHome flash, further updates work through the normal ESPHome OTA.

### Switching from an OTA password

The example configs use `encryption:` in the `ota:` block. It takes the key from `api: encryption:`, so OTA
needs no secret of its own, and it cannot be combined with `password:`. ESPHome 2026.9.0 or newer is required.

- The device already runs a build from ESPHome 2026.9.0 or newer with an `api: encryption: key`: replace
  `password:` with `encryption:` and update as usual.
- The device runs an older build: it cannot encrypt yet. Allow a plaintext upload for one update, then remove
  both extra lines and update again:

```yaml
ota:
  - platform: esphome
    allow_partition_access: true
    password: !secret ota_password   # the password of the running build, for this update only
    encryption:
      allow_plaintext_upload: true   # for this update only
```

### Flashing via UART

To enter download mode, short **pad 7 (GPIO9)** to **pad 4 (GND)** while powering on the device. Release after boot.

### Backup the Original Firmware

Always back up the original firmware before flashing. The dump contains your Wi-Fi credentials
and Shelly cloud data: keep it private. Check with `espefuse.py --port <port> summary` that flash
encryption is off before flashing over UART, otherwise the device will not boot.

```bash
esptool.py --chip esp32c3 --port /dev/ttyUSB0 --baud 460800 \
  --before no-reset --after no-reset \
  read_flash 0 0x800000 shelly-ht-gen3-backup.bin
```

### Compile and Flash (UART)

```bash
esphome compile shelly-ht-gen3.yaml
esptool.py --chip esp32c3 --port /dev/ttyUSB0 --baud 460800 \
  write_flash 0x0 .esphome/build/shelly-ht-gen3/build/firmware.factory.bin
```

## Basic Configuration (USB Powered)

```yaml file=config.yaml
```

## Battery Powered Configuration (Deep Sleep)

Wi-Fi, API, OTA and time are already part of the file; fill in `wifi_ssid`, `wifi_password` and `api_key` in your `secrets.yaml`.

```yaml file=battery-deep-sleep.yaml
```

## Display Layout

The UC8119 segment display has the following layout (all segments shown):

```text
+--------------------------------------------+
|                                            |
|  88:88            Arrow  Battery           |
|  T1 T2 : T3 T4     ^    [||||]             |
|                                            |
|  88.8              [8] °                   |
|  D1 D2 . D3       UNIT (C/F)               |
|  Temperature                               |
|                                            |
|  Frost Heat Vent  ?  Calendar              |
|   *     ~    @    =    #                   |
|                                            |
|  Signal  BT  Globe      88 %               |
|  ||||    *    @         H1 H2              |
|                         Humidity           |
|                                            |
+--------------------------------------------+
```

**Zones:**

| Zone | Digits | Function |
|------|--------|----------|
| Top left | T1 T2 : T3 T4 | Clock (HH:MM) |
| Top right | Arrow + Battery | Arrow, 5-segment battery |
| Center left | D1 D2 . D3 | Temperature (XX.X) |
| Center right | UNIT | °C/°F (small digit + °) |
| Icon row 1 | ❄ ♨ ❀ ☰ 📅 | Frost, Heat, Vent, ?, Cal |
| Icon row 2 | Signal, BT, Globe | WiFi, Bluetooth, Globe |
| Bottom right | H1 H2 % | Humidity (XX%) |

## Battery Measurement

The battery voltage is measured via GPIO4 (ADC1) through a voltage
divider (÷3). The measurement circuit requires GPIO18 to be set HIGH
to enable the power path before reading. The component handles this
automatically via the `battery_power_enable` output.

- **4× AA (LR6):** 4.0V (empty) to ~6.4V (fresh). Defaults are `battery_empty_voltage: 4.0` and
  `battery_full_voltage: 6.0`; the default for `battery_divider` is the measured value 3.0
- **ADC range:** ~1.33V to ~2.13V after divider
- **GPIO5:** Power source: LOW when running on batteries, HIGH when running on USB, also with batteries
  inserted. The example configs therefore use `inverted: true`
- **GPIO8:** USB detection (HIGH when USB connected)

## Deep Sleep Behavior

The component auto-detects deep sleep mode from the YAML config:

- **WiFi wake** (every Nth cycle): Full boot, SNTP time sync. Ends about 2 s after the display is drawn,
  the clock is synced and Home Assistant (or the MQTT broker) is connected; `run_duration` is the
  upper limit if one of them is not reachable
- **Non-WiFi wake** (other cycles): No WiFi, system clock, fast. It waits up to 5 s for
  a fresh SHT31 reading and falls back to the cached value after that. The `component.update` in
  `on_boot` requests the reading right away; without it the first one comes at a random time within 5 s
- **USB powered (with or without batteries inserted):** Deep sleep prevented, always-on mode, battery icon
  hidden. When USB is unplugged and the device goes on with batteries, the `on_press` handler of
  `batt_presence` allows deep sleep again. Keep that handler in your own YAML.
- **Sensor failure:** the first two wakes without a reading show the cached value, from the third one
  on the display shows dashes (`---` / `--`) until the sensor answers again.
- **Button press (GPIO0):** Wakes device from deep sleep with WiFi and keeps it awake for the full
  `run_duration`. Use this for OTA updates

The `on_ready` trigger fires when a timer wake has done its work (with and without WiFi), allowing
the YAML to control when to enter deep sleep. `deep_sleep.enter` ignores `deep_sleep.prevent`: if you
keep the device awake with a switch or from Home Assistant, check that condition in `on_ready`. The `on_shutdown` handler
saves the framebuffer to RTC memory, enabling partial refresh on the
next wake (no white flash).

## Known Limitations

- **OTA from Shelly firmware needs ShellyOTA:** Only tested with stock firmware 2.0.1 
  and the battery must be at least 35 %. UART flashing remains available as a fallback.
- **Clock drift in deep sleep:** the board has no 32 kHz crystal, so the clock runs on the internal RC
  oscillator between SNTP syncs. With `wifi_update_every: 20` it can be off by a minute or more.
- **Display range:** from -10 down and from 100 up (°F) the temperature is shown in whole degrees
  without a decimal point, because the panel only has three digits.
  With `time_format: 12h` and `am_pm_indicator: leading_zero`, AM and PM cannot be told apart at 10, 11 and 12 o'clock.
- **Sensor failure in always-on mode:** dashes are only shown if the sensor reports NaN. The SHT31
  driver publishes nothing when a read fails, so there the last value stays on the display.
- **`wifi_signal_sensor` has no effect:** the signal bars are read live from the WiFi component.
- **Battery percentage accuracy:** The voltage-to-percentage mapping
  may need calibration for your battery chemistry and temperature.
  Default range (4.0V–6.0V) is for 4× AA alkaline batteries.
