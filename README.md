# JC8012 zenelejatszo

Ez a Guition / JC8012P4A1 (ESP32-P4 + ESP32-C6) gyari telefonos menujen alapulo zenelejatszo.
A gyari kepernyo megmaradt, a Music Player pedig az SD-kartyan levo MP3 fajlokat jatsza le, demo dalok nelkul.

## Hardver

- Lap: JC8012P4A1, ESP32-P4, ESP32-C6
- Kijelzo: JD9365, 800x1280, regi panel init
- Erintes: GSL3680
- SD: SDMMC slot 0, `/sdcard`
- Hang: a lap sajat kodekje, MP3 Helix dekoderrel
- Bluetooth: Classic / Soft-BR az ESP32-C6-on, ESP-Hosted SDIO-n

## Mit tud

- A gyari telefonos menu megmarad
- A Music Player az SD kartya MP3 fajljait listazza, mappankent
- A mappak gorgeteskor a helyukon maradnak
- Lepteteskor a jatszott szam a lista kozepere kerul
- Kereses, keveres, ismetles, tekeres
- Bluetooth a Music Playeren belul: parositas, utolso eszkoz megjegyzese, tavvezerlo, hangero
- 60 masodperc tetlenseg utan a kepernyo elalszik, erintesre felebred

A Bluetooth a Music Playeren belul van. A Settings menu Bluetooth kapcsoloja ettol kulon ut.

## Mappak

- `forras/` a fordithato projekt, Bluetooth koddal egyutt
- `firmware/` a kesz feltoltheto kepek
- `gyari/` az eredeti gyari firmware
- `hardver/` a lap rajzai es leirasai
- `OLVASS_EL.txt` rovid magyar leiras

## Gyors feltoltes

A kesz alkalmazas: `firmware/esp_brookesia_demo.bin`

```text
python -m esptool --chip esp32p4 --port COM11 --baud 460800 --before default_reset --after hard_reset write_flash --flash_mode dio --flash_freq 80m --flash_size 16MB 0x10000 firmware/esp_brookesia_demo.bin
```

Windowson a `FELTOLTES.bat COM11` ugyanezt csinalja. Az SD-kartyat ne formazd.

## Forditas

A projekt a `forras` mappaban van. Kornyezet: PlatformIO, pioarduino, ESP-IDF 5.5.4, kornyezet neve `jc8012-factory`.

```text
pio run -e jc8012-factory
```

Ha a `pio run` Windowson a hianyzo SCons miatt megall, a mar lekonfiguralt build Ninja-val is elkeszitheto:

```text
ninja gen_project_binary
```

## Licenc

A sajat modositasok Apache-2.0 alatt hasznalhatok, ugyanugy, mint a gyari ESP-Brookesia pelda.
A `forras/third_party/esp32-p4-c6-le-audio` konyvtar az ernimen7/esp32-p4-c6-le-audio projektbol szarmazik, MIT licenccel.
A gyari Brookesia / BSP kod Espressif Apache-2.0 licencu.
