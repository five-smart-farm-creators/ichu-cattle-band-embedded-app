# Changelog

All notable changes to this project are documented in this file.

The format follows [Keep a Changelog](https://keepachangelog.com/en/1.1.0/) and the project uses [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [Unreleased]

## [1.0.0] - 2026-12-04

### Added

- Low-power profile: after a rest period the collar sleeps in ESP32 deep sleep and wakes on a timer or on motion through the MPU-6050 INT pin (GPIO7 on the ESP32-S3, GPIO36 on the classic ESP32). The sleep interval can be changed with the `sleep-interval <ms>` serial command.
- Pin map for the classic ESP32-WROOM-32 board of the physical prototype, selected from the build target; the ESP32-S3 map is unchanged.

### Fixed

- A freshly flashed collar, and every Wokwi run, starts its boot counter at a random value, so its event ids no longer repeat ones the Edge API already stored.

### Changed

- The end-to-end Wokwi job reaches the Edge API through a Pinggy tunnel.

## [0.2.0] - 2026-11-25

### Added

- Published Wokwi web project, linked from `wokwi-project.txt` and the README.

### Changed

- `kDeviceId` moves from `CollarConfig.h` to `CollarSecrets.h`, because the ICHU service issues a different id to each registered collar.
- Migrated to the Modest IoT Nano Framework v1.3.0: sensors, Wi-Fi, HTTP delivery, the offline queue and NTP come from the framework. The Edge JSON body does not change.
- The collar sends its device key as `Authorization: ApiKey <key>`, which the Edge API accepts next to `X-API-Key`.
- Readings that cannot be sent wait in LittleFS (60 readings) instead of NVS, and are replayed after the next successful send.
- The activity index is the RMS deviation from 1 g over each reporting interval, and the methane index is computed from the raw ADC counts instead of millivolts.
- `GPS receiver not responding` is no longer sent, because the framework `GeolocationSensor` cannot report it. The DS18B20 keeps the DallasTemperature driver, which the framework `OneWireTemperatureSensor` cannot replace in Wokwi.

### Removed

- The BLE route to the portable gateway and its configuration. The firmware sends over Wi-Fi only.

## [0.1.1] - 2026-11-14

### Added

- End-to-end Wokwi job `end-to-end` in the Git Flow checks, which runs the collar firmware against a real Edge API and checks that a 41 °C body temperature raises a Critical Temperature alert.

## [0.1.0] - 2026-11-14

### Added

- Wokwi CI scenario `tests/collar-sensors.test.yaml`, run by the `build` job when the `WOKWI_CLI_TOKEN` secret exists.
- Sensor readings for body temperature (DS18B20), movement (MPU-6050), position (NEO-6M GPS) and battery level.
- Activity index computed from accelerometer samples over each 10 s reporting interval.
- Buffer of 60 pending readings that are retried when a route is unavailable.
- Telemetry delivery over HTTP to the Edge API on Wi-Fi, and over BLE to the Portable Edge Gateway when a gateway is subscribed.
- Wokwi simulation with a NEO-6M chip whose sliders move the simulated collar.
- Persistent queue in NVS: pending readings survive reboots and power loss.
- `invalid_reasons` in the telemetry body for a body temperature, activity index or position that its sensor cannot provide.
- `build` job in the Git Flow checks workflow, which compiles the firmware on every pull request.
- Heart rate from an SP-203 pulse sensor (median beat interval per reporting interval) and a 0–100 methane index from an MQ-2 gas sensor, sent as `heart_rate` and `methane_index` with their own invalid reasons.
- Wokwi `pulse-sensor` chip with a heart rate slider, and the MQ-2 gas sensor in the simulated circuit.

### Fixed

- The compiled Wokwi GPS chip `gps-neo6m.chip.wasm` is committed, so a fresh clone simulates the GPS.
- A body temperature outside 30–45 °C is sent in `invalid_reasons` as `Temperature out of physiological range` instead of making the edge reject the whole reading with 400.

### Changed

- Wi-Fi credentials, the Edge API address and the device API key move from `CollarConfig.h` to `CollarSecrets.h`, which is git-ignored; a fresh clone builds with the values of `CollarSecrets.example.h`.
- BLE is disabled by default (`kBleEnabled = false`); the demo and Wokwi use Wi-Fi.

[Unreleased]: https://github.com/five-smart-farm-creators/ichu-cattle-band-embedded-app/compare/v0.1.1...develop
[0.1.1]: https://github.com/five-smart-farm-creators/ichu-cattle-band-embedded-app/compare/v0.1.0...v0.1.1
[0.1.0]: https://github.com/five-smart-farm-creators/ichu-cattle-band-embedded-app/releases/tag/v0.1.0
