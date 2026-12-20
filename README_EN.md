[中文](README.md) | English

# ESP32-P4 Music Player

**An ESP32-P4 dev board and a 5-inch touch screen, turned into a desktop music player with album art and synced lyrics.** Copy songs to a TF card, insert it and press play. No phone, no network, no companion software.

<p align="center"><img src="docs/playing.png" width="300" alt="Now playing: cover, title, three lyric lines, progress bar and controls"> <img src="docs/lyrics.png" width="300" alt="Full-screen lyrics"> <img src="docs/library.png" width="300" alt="Library list with a mini player bar"></p>
<p align="center"><sub>Rendered on a PC from the real UI code with demo songs and artwork. These are not photos of a device.</sub></p>

| Feature | How |
| --- | --- |
| **MP3 and WAV** | MP3 (MPEG-1/2/2.5 Layer III, CBR and VBR) and WAV (8/16/24/32-bit PCM, 32-bit float), decoded on the board |
| **Synced lyrics** | Reads the `.lrc` file next to the song, highlights the current line, tap the cover for full-screen lyrics |
| **Album art** | Looks for `<song>.jpg`, then `cover.jpg` / `folder.jpg` in the folder, then the picture embedded in the MP3 |
| **CJK text** | Titles, artists and lyrics in UTF-8, UTF-16 or GBK. The font covers Simplified Chinese, common Traditional characters and kana |
| **Touch controls** | Library list, previous / next, seek, volume, in order / repeat one / shuffle |
| **Fails politely** | No card, broken files and a card pulled out mid-song all show a message and a rescan button. The card is never formatted |

> **Status:** builds with ESP-IDF v5.5.3. Decoding, tags, lyrics, library scanning and the touch flow have automated tests that run on a PC. **It has not been run on the board yet: sound from the speaker, the screen and the TF card are all untested on hardware.** Treat it as a first test firmware and please open an [issue](../../issues) if something is wrong. The per-item test record is in [docs/TESTING.md](docs/TESTING.md) (Chinese).

The on-screen text is Chinese.

## Hardware

- **ESPP4-A dev board** (ESP32-P4 DevKit v1.1) with its 5-inch MIPI-DSI touch screen.
- A small speaker on the board's speaker connector (on-board ES8311 codec and NS4150 amplifier, mono).
- A TF card formatted as FAT32.
- A USB-C cable or 5 V supply.

Buy: [Doiting store](https://www.doiting.com/product/esp32-p4-development-board-with-espp4-a-module-dual-core-risc-v-dual-band-wi-fi-6-bluetooth-5-4-mipi/) (international) · [Taobao](https://item.taobao.com/item.htm?id=1095988190697) (China).

Other ESP32-P4 boards need their own board setup (`main/board.c` and the board definition under `third_party/ESPP4-A`).

## Prepare the card

Put music in a `Music` folder, up to three folder levels deep. Without a `Music` folder the whole card is scanned.

```text
Music/
├── Summer Wind.mp3
├── Summer Wind.lrc     lyrics with the same name (optional)
├── Summer Wind.jpg     cover with the same name (optional)
└── Some Album/
    ├── 01 First.mp3
    ├── 02 Second.wav
    └── cover.jpg       one cover for the whole folder (optional)
```

- The list is sorted by file name, with `2.mp3` before `10.mp3`. The playing page prefers tags (ID3v1, ID3v2.2 to 2.4) and falls back to the file name.
- At most 2000 tracks are listed.
- Covers must be baseline JPEG. Progressive JPEGs show the placeholder.
- exFAT is not supported. Format cards of 64 GB and larger as FAT32.

## Install

**Flash a release:** download the firmware package from [Releases](../../releases) and follow [docs/FLASH.md](docs/FLASH.md) (Chinese, commands are plain esptool).

**Build it yourself:** ESP-IDF v5.5 or newer (built here with v5.5.3).

```sh
git clone --recursive https://github.com/SmartArduino/esp32-p4-music-player
cd esp32-p4-music-player
idf.py build
idf.py -p /dev/ttyUSB0 flash monitor
```

ESP32-P4 v3.x chips need esptool 4.12.0 or newer (`pip install -U esptool` inside the ESP-IDF environment). Flashing replaces the firmware on the board. Back it up first if you want it back.

## Use

1. **Insert the card and power on.** The library appears after a scan. The top-right button scans again, for example after swapping cards.
2. **Tap a song** to play it. The line at the top says where the sound comes from and where it goes.
3. **Tap the cover** for full-screen lyrics, tap again to go back.
4. **Drag the progress bar** to seek and **the volume bar** to change volume. The top-right button switches between in order, repeat one and shuffle. Volume and mode are remembered.
5. **Top-left** returns to the library. The bar at the bottom pauses, and tapping it returns to the playing page.

## Known limits

- The speaker output is mono: left and right are averaged.
- No FLAC, AAC, OGG or APE.
- After seeking in a VBR MP3 the time shown can be off by a fraction of a second up to a second or two.
- There is a short pause between tracks (no gapless playback).
- Offline only: no online lyrics, radio or streaming.

## Tests

```sh
bash test/run.sh        # Linux or WSL with GCC, CMake, Ninja, libpng-dev and Python 3
```

This runs unit tests for decoding, tags, lyrics and the library under AddressSanitizer, then renders the real `main/ui.c` on the PC, drives it with simulated touches and writes the screenshots in `docs/`.

## Roadmap

Not done yet, help is welcome:

- FLAC and AAC decoding
- Internet radio (the board has 2.4 GHz and 5 GHz Wi-Fi)
- A remote display for what your phone is playing (Spotify, Apple Music)
- AirPlay speaker
- A [PXA](https://github.com/SmartArduino/pxa-workspace) app version of the player

## Related projects

- [ESPP4-A](https://github.com/SmartArduino/ESPP4-A): board documentation, drivers and examples
- [PXA](https://github.com/SmartArduino/pxa-workspace): an app system for ESP32 devices, [pxa.doit.am](https://pxa.doit.am)
- [esp32-p4-mijia-panel](https://github.com/SmartArduino/esp32-p4-mijia-panel): Mi Home control panel
- [esp32-p4-home-hub](https://github.com/SmartArduino/esp32-p4-home-hub): a small smart home hub
- [esp32-p4-ha-panel](https://github.com/SmartArduino/esp32-p4-ha-panel): Home Assistant panel with camera streaming
- [esp32-p4-airscope](https://github.com/SmartArduino/esp32-p4-airscope): dual-band Wi-Fi analyzer and BLE scanner
- [xiaozhi-esp32-p4-a](https://github.com/SmartArduino/xiaozhi-esp32-p4-a): XiaoZhi AI voice assistant
- [awesome-esp32-p4](https://github.com/SmartArduino/awesome-esp32-p4): a list of ESP32-P4 projects

## Credits and license

- MP3 decoding by [minimp3](https://github.com/lieff/minimp3) (CC0).
- UI built with [LVGL](https://github.com/lvgl/lvgl) (MIT). The font is a subset of Source Han Sans (SIL OFL 1.1).
- The feature set was informed by [Aurora Player](https://github.com/UNIZERSION/aurora-player), [ESP32-MiniWebRadio](https://github.com/schreibfaul1/ESP32-MiniWebRadio) and [MusicStation](https://github.com/ralihachev/MusicStation). None of their code is used.

Licensed under Apache-2.0. Third-party content is listed in [NOTICE](NOTICE). Play only music you have the right to play.
