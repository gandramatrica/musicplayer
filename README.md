# JC8012 Music Player

This is a music player for the Guition / JC8012P4A1 board (ESP32-P4 + ESP32-C6).
It keeps the factory phone menu. Music Player plays MP3 files from the SD card, with no demo songs.

The player screen itself is in Hungarian. This repository documentation is in English.

Edited and verified with Cursor.

![Music Player on the JC8012 panel](kepek/music-player.jpg)

![Factory phone menu](kepek/phone-menu.jpg)

![JC8012P4A1 front panel](hardver/board1.jpg)

![JC8012P4A1 board](hardver/board2.jpg)

## Hardware

- Board: JC8012P4A1, ESP32-P4, ESP32-C6
- Display: JD9365, 800x1280, old panel init
- Touch: GSL3680
- SD: SDMMC slot 0, `/sdcard`
- Audio: onboard codec, Helix MP3 decoder
- Bluetooth: Classic / Soft-BR on the ESP32-C6, over ESP-Hosted SDIO

## Features

- Factory phone menu stays in place
- Music Player lists SD-card MP3 files by folder
- Folder tiles stay in place while the song list scrolls
- Skipping a track centers the current song in the list
- Search, shuffle, repeat, and seek
- Bluetooth inside Music Player: pairing, last device memory, remote control, volume
- The screen sleeps after 60 seconds of inactivity and wakes on touch

Bluetooth is inside Music Player. The Bluetooth switch in Settings is a separate path.

## Folders

- `forras/` buildable project, including the Bluetooth code
- `firmware/` ready-to-flash images
- `gyari/` original factory firmware
- `hardver/` board drawings and manuals
- `OLVASS_EL.txt` short notes for this snapshot

## Quick flash

Ready application: `firmware/esp_brookesia_demo.bin`

```text
python -m esptool --chip esp32p4 --port COM11 --baud 460800 --before default_reset --after hard_reset write_flash --flash_mode dio --flash_freq 80m --flash_size 16MB 0x10000 firmware/esp_brookesia_demo.bin
```

On Windows, `FELTOLTES.bat COM11` does the same. Do not format the SD card.

A ready release is also published here:
https://github.com/gandramatrica/musicplayer/releases/tag/v1.0.0

## Build

The project is in the `forras` folder. Environment: PlatformIO, pioarduino, ESP-IDF 5.5.4, environment name `jc8012-factory`.

```text
pio run -e jc8012-factory
```

If `pio run` stops on Windows because SCons is missing, an already configured build can be made with Ninja:

```text
ninja gen_project_binary
```

## License

The local changes can be used under Apache-2.0, the same as the factory ESP-Brookesia example.
`forras/third_party/esp32-p4-c6-le-audio` comes from the ernimen7/esp32-p4-c6-le-audio project, under the MIT license.
The factory Brookesia / BSP code is Espressif Apache-2.0.
