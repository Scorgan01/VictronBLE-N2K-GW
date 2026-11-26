# VictronBLE-N2K-GW

A gateway that reads **Victron Energy** devices over **Bluetooth LE ("Instant Readout")** and sends their data to an **NMEA 2000** network. Built for the **M5Stack Atom Lite** with an **M5Stack CAN Unit**.

The main use is a **Victron SmartShunt / BMV** battery monitor. Every other device type that the [victronble](https://gitea.sh3d.com.au/Sh3d/VictronBLE) library decodes is supported too: SmartSolar MPPT, Orion DC-DC, Blue Smart AC chargers, and Phoenix / Multi RS / VE.Bus inverters. One gateway handles up to 8 devices.

No pairing is needed. The gateway only listens to the encrypted broadcasts that Victron devices send about once per second.

## NMEA 2000 output

| Victron device | PGNs sent | Data |
|---|---|---|
| Battery monitor (SmartShunt, BMV) | 127508 Battery Status | voltage, current, temperature (if the aux input is a temperature sensor) |
| | 127506 DC Detailed Status | state of charge, state of health (configured), time remaining, capacity (configured) |
| | 127508 (aux instance) | starter battery voltage, if the aux input is set to "starter battery" |
| | 127513 Battery Configuration (every 10 s) | type, chemistry, nominal voltage, capacity, Peukert exponent, charge efficiency |
| Solar charger (MPPT) | 127507 Charger Status, 127508 | charge state, output voltage and current |
| DC-DC converter (Orion) | 127507 Charger Status, 127508 | charge state, output voltage and current |
| AC charger (Blue Smart) | 127507 Charger Status, 127508 per output | charge state, voltage and current of outputs 1–3 |
| Inverter (Phoenix, Multi RS, VE.Bus) | 127750 Converter Status, 127508 | operating state, temperature / overload / low-voltage alarms, battery voltage and current |

- Values the device reports as "not available" are sent as N/A, never as 0. Examples: SOC before the shunt has synchronised, time remaining while idle.
- If a device sends nothing for 10 s (configurable), the gateway stops sending its PGNs instead of repeating old values.
- Battery capacity and state of health are not part of the Bluetooth data. You set them on the configuration page.

## Hardware

| Part | Notes |
|---|---|
| M5Stack Atom Lite | ESP32-PICO-D4, 4 MB flash |
| M5Stack CAN Unit (CA-IS3050G) | connected to the Atom header pins: **CAN TX = G22, CAN RX = G19** |
| NMEA 2000 drop cable | CAN H / CAN L to the CAN Unit; power the Atom from the bus through a 12 V → 5 V converter |

To use other pins, change `ESP32_CAN_TX_PIN` and `ESP32_CAN_RX_PIN` in `platformio.ini`.

## Getting started

1. **Install** [PlatformIO](https://platformio.org/) (VS Code extension or CLI).
2. **Create your secrets files** from the examples. Neither file is ever committed (see `.gitignore`):
   ```sh
   cp include/WiFiSecrets.h.example include/WiFiSecrets.h       # required
   cp include/VictronSecrets.h.example include/VictronSecrets.h # optional
   ```
   - In `WiFiSecrets.h`, set the WiFi access point name and password and the web login.
   - `VictronSecrets.h` sets a default device. You can skip it and configure all devices on the web page instead.
3. **Enable Instant Readout on the Victron device.** In VictronConnect: device → Settings → Product info → *Instant readout via Bluetooth* = on. Then *Instant readout details* → *Show* gives you the MAC address and the 32-character encryption key.
4. **Build and flash:**
   ```sh
   pio run -e m5stack-atom -t upload      # with serial debug log
   pio run -e m5stack-atom-release -t upload  # without serial log
   ```
   Later updates can be flashed over WiFi at `/update`, using `.pio/build/<env>/firmware.bin`.

## Configuration and web interface

After power-up the gateway opens a WiFi access point for **5 minutes**. **Hold the button for 2 s** to reopen it, or to extend it while it is running. Connect to the access point, then open `http://victrongw.local` (or `http://192.168.21.1`). Every page asks for the web login from `WiFiSecrets.h`.

| Page | Purpose |
|---|---|
| `/` | status of every device: type, signal strength, data age, current values |
| `/config` | devices (name, MAC, key, N2k instances), battery parameters, send interval. Also lists Victron devices nearby that aren't configured yet, with their MAC addresses. |
| `/log` | live debug log |
| `/update` | firmware update |

Saving the configuration stores it in flash memory (NVS) and restarts the gateway. Stored keys are never shown on the page; leave the key field empty to keep the stored one.

**N2k instances:**
- **Battery monitors:** *instance* is the house battery (default 2), *aux instance* is the starter battery (default 3).
- **Chargers and inverters:** *instance* is the device itself, *aux instance* is the battery it charges.

### Status LED

| Color | Meaning |
|---|---|
| green | all configured devices deliver data |
| yellow | some devices deliver data |
| red | no device delivers data, or none is configured |
| blinking blue | WiFi access point is up |

## Limitations

- Midpoint voltage (BMV aux mode "midpoint") is not decoded by victronble 0.7.2.
- Consumed Ah, solar PV power and daily yield have no standard NMEA 2000 PGN. They only appear in the log and on the status page.
- victronble 0.7.2 lists Smart Lithium, Lynx Smart BMS, Smart Battery Protect and DC Energy Meter as device types but cannot decode them. The gateway detects these devices but sends nothing for them.
- Chargers and inverters report their output via PGN 127508 on their own instance, so some displays list them as additional batteries.

## Libraries

| Library | License |
|---|---|
| [NMEA2000](https://github.com/ttlappalainen/NMEA2000) and [NMEA2000_esp32](https://github.com/ttlappalainen/NMEA2000_esp32), Timo Lappalainen | MIT |
| [victronble](https://gitea.sh3d.com.au/Sh3d/VictronBLE) 0.7.2, Scott Penrose | MIT |
| [ESPAsyncWebServer](https://github.com/ESP32Async/ESPAsyncWebServer), [AsyncTCP](https://github.com/ESP32Async/AsyncTCP) | LGPL-3.0 |
| Arduino-ESP32 core 2.0.17 (espressif32 platform 6.13.0), ESP32 BLE Arduino | LGPL-2.1+, Apache-2.0 |

## Credits

- N2k handling is based on code by [AK-Homberger](https://github.com/AK-Homberger).
- The web OTA update builds on the ArduinoOTA example and work by Rui Santos ([randomnerdtutorials.com](http://randomnerdtutorials.com)).
- The OTA page design was inspired by [lastminuteengineers.com](https://lastminuteengineers.com/esp32-ota-web-updater-arduino-ide/).

This project is not affiliated with or supported by Victron Energy.

## License

Copyright (C) 2026 Ulrich Meine

This program is free software: you can redistribute it and/or modify it under the terms of the **GNU General Public License v3.0 or later**. See [LICENSE](LICENSE).
