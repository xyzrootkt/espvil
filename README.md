# ESPVil

**ESPVil** is an ESP32-S3-based portable hardware experimentation platform inspired by multifunctional handheld tools. It combines a graphical interface, Lua scripting, wireless capabilities, USB support, and hardware utilities in a compact device.

The project is built with **ESP-IDF** and **LVGL**, with a modular architecture designed to support additional hardware features and applications.

> **Project status:** Active development. Features and interfaces are subject to change.

## Features

- **Graphical interface** powered by LVGL 9.
- **Lua scripting** for custom applications and hardware interactions.
- **Wi-Fi support** with network scanning and wireless file transfer.
- **BLE support** with passive device discovery and a generic test peripheral.
- **USB support** for compatible USB devices and storage functionality.
- **Button navigation** with optional keyboard input.
- **Audio feedback** through a configurable buzzer.
- **Modular architecture** based on ESP-IDF components.

## Hardware

| Component  | Specification                |
| ---------- | ---------------------------- |
| MCU        | ESP32-S3-WROOM-1             |
| Flash      | 16 MB                        |
| PSRAM      | 8 MB                         |
| Display    | ST7789                       |
| Resolution | 320 × 240                    |
| Wireless   | Wi-Fi 2.4 GHz / Bluetooth LE |
| Framework  | ESP-IDF v6.1                 |

## Software Stack

| Technology | Purpose                 |
| ---------- | ----------------------- |
| ESP-IDF    | Firmware framework      |
| C          | Firmware implementation |
| LVGL 9     | Graphical interface     |
| Lua        | User scripting          |
| NimBLE     | Bluetooth Low Energy    |
| CMake      | Build system            |

## Wireless Features

### Wi-Fi

ESPVil supports Wi-Fi connectivity and wireless file transfer.

The transfer subsystem is designed to provide a simple way to upload files to the device over a local network.

### Bluetooth Low Energy

The BLE subsystem uses NimBLE and provides two main capabilities:

- **Passive scanning** — discovers nearby BLE advertisements and displays available device information.
- **Test peripheral** — exposes a generic custom GATT service for testing BLE communication with ESPVil.

The test peripheral is intended for development and experimentation with devices and services owned by the user.

BLE is independent of the Wi-Fi file-transfer subsystem.

## Lua Scripting

ESPVil includes a Lua runtime that allows users to create and execute custom scripts.

The firmware exposes device functionality through the global `espvil` Lua API.

Example:

```lua
espvil.print("Hello from ESPVil!")
espvil.beep(1800, 100)
```

Wireless functionality is also exposed through Lua APIs as the corresponding subsystems are implemented.

Example BLE interface:

```lua
local devices = espvil.ble_scan(10)

for i, device in ipairs(devices) do
    espvil.print(device.name)
    espvil.print(device.address)
    espvil.print(tostring(device.rssi))
end
```

## Building

### Requirements

- ESP-IDF v6.1
- Python 3
- CMake
- Ninja
- Git
- ESP-IDF-supported toolchain for ESP32-S3

### Configure the environment

Follow the official ESP-IDF installation instructions:

https://docs.espressif.com/projects/esp-idf/en/stable/esp32s3/get-started/

Activate the ESP-IDF environment, then navigate to the project directory.

### Build

```bash
idf.py set-target esp32s3
idf.py reconfigure
idf.py build
```

### Flash

Replace `/dev/ttyACM0` with the appropriate serial device:

```bash
idf.py -p /dev/ttyACM0 flash
```

### Monitor

```bash
idf.py -p /dev/ttyACM0 monitor
```

Build, flash, and monitor in one command:

```bash
idf.py -p /dev/ttyACM0 flash monitor
```

## Development

ESPVil is designed as a modular firmware project.

When adding new functionality:

1. Prefer a dedicated ESP-IDF component.
2. Keep public interfaces in component headers.
3. Declare dependencies explicitly in `CMakeLists.txt`.
4. Avoid unnecessary coupling between subsystems.
5. Keep hardware configuration centralized.
6. Test changes on the actual ESP32-S3 hardware.

## Roadmap

- [x] ESP32-S3 firmware foundation
- [x] LVGL-based graphical interface
- [x] Lua scripting runtime
- [x] Wi-Fi subsystem
- [x] Wi-Fi file transfer
- [x] Basic hardware input and audio feedback
- [ ] Dedicated NimBLE manager
- [ ] Passive BLE scanner
- [ ] Custom BLE GATT test peripheral
- [ ] Lua BLE API
- [ ] Component-based project architecture
- [ ] Expanded USB functionality
- [ ] Additional Lua hardware APIs
- [ ] UI improvements and application management

## Disclaimer

ESPVil is an experimental hardware and firmware project intended for educational purposes, personal development, and authorized testing.

Only use wireless and hardware functionality with devices and systems you own or have permission to test.

## License

See the [LICENSE](LICENSE) file for licensing information.
