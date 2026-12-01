# Space Demo

[![Build](https://github.com/kodeckproject/space-demo/actions/workflows/compile.yml/badge.svg)](https://github.com/kodeckproject/space-demo/actions/workflows/compile.yml)

A small space shooter, the first game written for the [Kodeck](https://kodeck.tech) test bench (25 Nov 2026). Fly with the analog stick, shoot the enemy waves, drop bombs, and beat your high score. The high score is kept in flash memory, so it survives switching off.

This is the bench sketch as it is: it talks to the screen, stick, buttons and amplifier directly through LovyanGFX and the ESP32 I2S driver, without the [Kodeck library](https://github.com/kodeckproject/kodeck-library). Comments in the code are in Russian.

## Controls

| Control | Pin | Action |
|---|---|---|
| Stick | IO4 (X), IO5 (Y) | Fly; the further you push, the faster |
| A | IO17 | Fire; hold for automatic fire |
| B | IO18 | Bomb: destroys every enemy on screen (3 per game) |
| Y | IO47 | Start / pause (called `START` in the code) |
| X | IO0, the BOOT button | Sound on / off (called `SELECT` in the code) |

Do not touch the stick while the game starts: for half a second it measures the stick centre.

## Hardware

- ESP32-S3-DevKitC-1 N16R8
- 3.2" ILI9341 display, SPI: SCK IO12, MOSI IO11, CS IO10, DC IO13, RST IO14, backlight IO21
- PSP-1000 type analog stick on IO4 / IO5
- MAX98357A amplifier: BCLK IO9, LRC IO6, DIN IO7, SD IO15

No memory card is needed.

## Build

Arduino IDE with "esp32 by Espressif Systems" 3.x and the LovyanGFX library (by lovyan03). Open `SpaceDemo/SpaceDemo.ino`.

Tools menu:
- Board: ESP32S3 Dev Module
- PSRAM: OPI PSRAM
- Flash Size: 16MB
- USB CDC On Boot: Enabled

If the picture is wrong, change the settings at the top of the sketch: `LCD_INVERT` (colours in negative), `LCD_BGR` (red and blue swapped), `LCD_ROTATION` (upside down), and `STICK_SWAP_XY`, `STICK_INVERT_X`, `STICK_INVERT_Y` for the stick.

## License

MIT, see [LICENSE](LICENSE).
