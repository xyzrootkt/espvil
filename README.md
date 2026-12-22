# espvil

Szkielet firmware pod ESP32-S3-N16R8 + ST7789 + 3 przyciski + buzzer.

## Budowanie

```bash
idf.py set-target esp32s3
idf.py build
idf.py -p /dev/ttyACM0 flash monitor
```

## Pinout

### ST7789 (SPI2)

| Sygnał | GPIO |
| ------ | ---- |
| SCLK   | 12   |
| MOSI   | 11   |
| RST    | 10   |
| DC     | 9    |
| CS     | 8    |
| BLK    | 7    |

### Przyciski (do GND, pull-up wewnętrzny)

| Funkcja | GPIO |
| ------- | ---- |
| Góra    | 4    |
| Dół     | 5    |
| Wybierz | 6    |

### Buzzer (LEDC PWM)

| Sygnał | GPIO |
| ------ | ---- |
| Buzzer | 17   |

### Wolne GPIO pod przyszłe moduły

- 1, 2 → sugerowane jako I2C (SDA/SCL) pod RFID (np. PN532) lub PCF8574
- 13-16, 18-21 → SPI pod CC1101 (Sub-GHz) lub inne

### Zarezerwowane / NIE używać

- 35-37 → oktalny PSRAM (N16R8)
- 0, 3, 45, 46 → piny strapping (boot mode)

## Co jest zrobione

- Inicjalizacja GPIO (przyciski, SPI, buzzer)
- Polling przycisków z debounce
- Sygnały dźwiękowe (ok / error / alert) na buzzerze
- Szkielet menu (nawigacja góra/dół/wybierz) - na razie wypisuje na UART
- Inicjalizacja magistrali SPI pod ST7789 (bez komend init samego panelu)

## Co dalej (TODO)

- Właściwa inicjalizacja ST7789 (SWRESET/SLPOUT/COLMOD/MADCTL/DISPON) i rysowanie menu na ekranie
  zamiast logu UART - albo komponent `esp_lcd_panel_st7789` z ESP-IDF, albo własny driver
- Moduł Wi-Fi scanner (`esp_wifi` + tryb promiscuous)
- Moduł IR (nadawanie/odbiór na TSOP + diodzie IR, np. `IRremoteESP32` lub `rmt` driver)
- Moduł RFID po dodaniu modułu (PN532/MFRC522)
- Moduł BadUSB (natywne USB OTG na ESP32-S3)

## Przesyłanie plików

Menu **Upload files** → wybierz **Wi-Fi hotspot** albo **Bluetooth LE**.
Limit 256 KiB na plik; nazwy tylko `A-Z a-z 0-9 . _ -`. USB musi być w trybie Lua.

- Wi-Fi: połącz się z siecią i hasłem z ekranu, otwórz http://192.168.4.1
- BLE: `python tools/espvil_send.py --via ble send plik.lua` (wymaga `pip install bleak`),
  przy parowaniu wpisz kod z ekranu
- Z PC po Wi-Fi: `python tools/espvil_send.py --via wifi send plik.lua`
