[中文](README.md) | English

# ESP32-P4 Music Player

**An ESP32-P4 dev board and a 5-inch touch screen, turned into a desktop music terminal with album art and synced lyrics.** Songs on a TF card, internet radio and AirPlay from an iPhone play through the board's speaker. For Spotify on your phone or computer, and for whatever your iPhone is playing, it works as a remote-control screen.

<p align="center"><img src="docs/playing.png" width="230" alt="Now playing: cover, title, three lyric lines, progress bar and controls"> <img src="docs/stations.png" width="230" alt="Source tabs and the station list"> <img src="docs/spotify.png" width="230" alt="Spotify remote page"> <img src="docs/lyrics.png" width="230" alt="Full-screen lyrics"></p>
<p align="center"><sub>Rendered on a PC from the real UI code with demo songs and artwork. These are not photos of a device. The interface is in Chinese.</sub></p>

**Board site:** [flash this firmware from the browser (beta)](https://p4a.doit.am/en/flash/?app=music) · [project page](https://p4a.doit.am/en/apps/music/) · [wiring and tutorials](https://p4a.doit.am/en/docs/)

## Five sources

A row of tabs at the top switches the source. The playing page always says where the sound comes from and where it goes.

| Source | Sound comes out of | What it does |
| --- | --- | --- |
| **Local** | the board's speaker | MP3 and WAV from the TF card, with covers, synced lyrics, and order / repeat one / shuffle |
| **Radio** | the board's speaker | MP3 internet radio over HTTP or HTTPS, shows the song title the station sends, your own stations in a file on the card |
| **AirPlay** | the board's speaker | AirPlay 1 receiver: pick "P4 Music" on an iPhone, iPad or Mac. Shows title, cover and progress |
| **Spotify** | your phone, computer or speaker | Remote screen: the track your account is playing, its cover and synced lyrics, with pause, skip, seek and volume |
| **iPhone** | the phone or its headphones (AirPods) | Bluetooth remote screen: title and progress of whatever the iPhone plays, with pause, skip and volume |

Local playback in detail:

| Feature | How |
| --- | --- |
| **MP3 and WAV** | MP3 (MPEG-1/2/2.5 Layer III, CBR and VBR) and WAV (8/16/24/32-bit PCM, 32-bit float), decoded on the board |
| **Synced lyrics** | Reads the `.lrc` file next to the song, highlights the current line, tap the cover for full-screen lyrics |
| **Album art** | A `.jpg` with the song's name, then `cover.jpg` / `folder.jpg` in the folder, then the picture embedded in the MP3 |
| **CJK text** | Titles, artists and lyrics in UTF-8, UTF-16 or GBK. The font covers Simplified Chinese, common Traditional characters and kana |
| **Fails gracefully** | No card, broken files and a card pulled out mid-song all show a message and let you rescan. It never formats your card |

> **Status:** builds with ESP-IDF v5.5.3. Decoding, radio stream parsing, the Spotify and iPhone protocol parsing and the touch flow have automated tests that run on a PC, and the radio decoder was checked against a capture of a real station. **It now runs on the P4-A board (2027-01-02):** the touch interface, the TF card library, play and pause, cover art, synced lyrics and the 2.4 GHz / 5 GHz Wi-Fi scan all work, and it plays from the card while connected to Wi-Fi. There is no hardware test record yet for speaker output and sound quality, long playback, playing radio stations, AirPlay, the Spotify sign-in or the iPhone Bluetooth remote. Treat it as test firmware and please report problems in [issues](../../issues). The test record is in [docs/TESTING.md](docs/TESTING.md) (Chinese).

**Not included:** a standalone Spotify speaker (Spotify Connect), AirPlay 2, sending sound to Bluetooth headphones, CarPlay. See [why](#what-is-not-included-and-why).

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

### Local music

1. **Insert the card and power on.** The library is scanned and listed. The refresh button at the top rescans (use it after swapping cards).
2. **Tap a song** to play it and open the playing page.
3. **Tap the cover** for full-screen lyrics, tap again to go back.
4. **Drag the progress bar** to seek and the **volume bar** to change volume. The top-right button switches order, repeat one and shuffle. Volume and mode are remembered.
5. **Top left** returns to the list. The bar at the bottom pauses, and a tap on it reopens the playing page.

### Wi-Fi

Tap the gear, pick a network and type its password (2.4 GHz and 5 GHz both work). The network is remembered. The settings sheet shows the board's address, which you need for the Spotify sign-in.

### Internet radio

Tap the radio tab, then a station. A few MP3 stations are built in (Radio Paradise, Radio Swiss).

To add your own, create `radio.txt` in the root of the TF card, one station per line as `name,address`, then tap refresh on the local tab.

```text
# name,address
My station,http://example.com:8000/stream.mp3
```

Only MP3 streams play. AAC and HLS (`.m3u8`) stations are reported as not MP3. For `.m3u` and `.pls` play lists the first address is used. A live stream cannot be seeked, and resuming after a pause joins what is on air then.

### AirPlay

With the board and the phone on the same Wi-Fi, pick "P4 Music" from the AirPlay list on an iPhone, iPad or Mac. The screen switches to the AirPlay tab by itself and shows title, cover and progress. Play, previous and next on the board are passed back to the phone.

This is AirPlay 1, not AirPlay 2: no multi-room sync, and the sound is a second or two behind the phone, so video will be out of sync.

### Spotify remote

The board does not play Spotify audio. It shows what your account is playing on another device and controls that device.

1. Create an app in the [Spotify developer dashboard](https://developer.spotify.com/dashboard) with the redirect URI `http://127.0.0.1:8888/callback` and the Web API enabled.
2. Open `http://<the board's address>/` in a browser on your phone or computer, enter the app's Client ID and follow the three steps. After you approve, the browser lands on a page that does not load. That is expected: paste the address from the address bar back into the setup page.
3. Tap the Spotify tab. Start playback on your phone or computer and the screen follows.

Pause, skip, seek and volume need Spotify Premium. Lyrics come from [LRCLIB](https://lrclib.net); without a match only the cover and title are shown. The sign-in is stored in the board's flash and the setup page has no password, so use it on a network you trust.

### iPhone remote (Bluetooth)

Tap the iPhone tab, then connect to "P4 Music" under Settings → Bluetooth on the iPhone and accept pairing. From then on the title and progress of whatever any app on the iPhone plays are shown, while the sound keeps coming from the phone or your AirPods. You can pause, skip and change the volume.

Bluetooth carries only titles and commands, no sound, so there is no cover, no lyrics and no seeking. To change phones, tap the forget button in the settings sheet and also forget the device on the phone.

## Known limits

- The on-board speaker is mono: left and right are mixed.
- No FLAC, AAC, OGG or APE files, and MP3-only radio.
- After seeking in a VBR MP3 the time shown can be off by a fraction of a second up to a second or two.
- There is a short gap between songs (no gapless playback).
- AirPlay volume follows the phone, and its delay is not compensated.
- One source at a time: switching stops what is playing.

## What is not included and why

| Feature | Why not |
| --- | --- |
| Standalone Spotify speaker (Spotify Connect) | The public implementation (cspot) is a reverse-engineered protocol with open reports of tracks failing to load, and its license does not fit this project |
| AirPlay 2, multi-room | The public ESP32 implementations are GPL-3.0 and cannot be merged into an Apache-2.0 project |
| Playing straight to AirPods or other Bluetooth headphones | Needs Bluetooth Classic (A2DP). The ESPP4-A module's radio has Wi-Fi and Bluetooth LE only, so it would take an extra Classic board |
| CarPlay | Needs Apple's MFi authentication chip and licence, which open firmware cannot lawfully provide |
| LE Audio | Needs custom radio firmware, and AirPods do not support it |

## Tests

```sh
bash test/run.sh        # Linux or WSL with GCC, CMake, Ninja, libpng-dev and Python 3
```

This runs unit tests for decoding, tags, lyrics, the library, radio streams and the iPhone and Spotify protocol parsing under AddressSanitizer (the Spotify tests need the cJSON source from ESP-IDF and say so when they skip), then renders the real `main/ui.c` on the PC, drives it with simulated touches and writes the screenshots in `docs/`.

## Roadmap

Not done yet, contributions welcome:

- Verify all five sources on real hardware
- FLAC and AAC decoding (AAC would open up many more stations)
- Station search (Radio Browser)
- Package the player as a [PXA](https://github.com/SmartArduino/pxa-workspace) app

## Related projects

- [ESPP4-A](https://github.com/SmartArduino/ESPP4-A): board documentation, drivers and examples
- [PXA](https://github.com/SmartArduino/pxa-workspace): an app system for ESP32 devices, [pxa.doit.am](https://pxa.doit.am)
- [esp32-p4-mijia-panel](https://github.com/SmartArduino/esp32-p4-mijia-panel): Mi Home control panel
- [esp32-p4-home-hub](https://github.com/SmartArduino/esp32-p4-home-hub): a small smart home hub
- [esp32-p4-ha-panel](https://github.com/SmartArduino/esp32-p4-ha-panel): Home Assistant panel with camera streaming
- [esp32-p4-airscope](https://github.com/SmartArduino/esp32-p4-airscope): dual-band Wi-Fi analyzer and BLE scanner
- [xiaozhi-esp32-p4-a](https://github.com/SmartArduino/xiaozhi-esp32-p4-a): XiaoZhi AI voice assistant
- [esp32-p4-live-voice](https://github.com/SmartArduino/esp32-p4-live-voice): live voice and video conversation with the OpenAI Live API, with Wi-Fi and API key set over Bluetooth from a web page (unofficial, not run on the board yet)
- [esp32-p4-cast](https://github.com/SmartArduino/esp32-p4-cast): a wireless display for Android phone mirroring, a PC screen shared from the browser, photos, and AirPlay and DLNA music (it builds, not run on the board yet)
- [esp32-p4-matter-panel](https://github.com/SmartArduino/esp32-p4-matter-panel): a Matter controller with a touch screen: scan a device's QR code with the camera, then control lights, blinds, climate, locks and sensors over the local network (it builds, not run on the board yet)
- [tessera-deck](https://github.com/SmartArduino/tessera-deck/tree/espp4-a): a touch macro panel for your PC on the same board, connected over USB (port of an MIT project; it builds, not run on the board yet)
- [tiny386](https://github.com/SmartArduino/tiny386/tree/espp4-a/esp/espp4a): a DOS PC with its keyboard on the touch screen; starts FreeDOS without a card (builds, not run on the board yet)
- [esp32flight](https://github.com/SmartArduino/esp32flight/tree/espp4-a): a desk flight radar with the aircraft around you, their routes, heights and types (builds, not run on the board yet)
- [draftling](https://github.com/SmartArduino/draftling/tree/espp4-a): a distraction-free writing device for Markdown, for a USB or Bluetooth keyboard (builds, not run on the board yet)
- [esp32-usb-to-airprint](https://github.com/SmartArduino/esp32-usb-to-airprint/tree/espp4-a): makes a USB printer an AirPrint printer (builds, not run on the board yet)
- [esp32-p4-airscope-pro](https://github.com/SmartArduino/esp32-p4-airscope-pro): Wi-Fi air-time analyzer and packet recorder for Wireshark (builds, not run on the board yet)
- [awesome-esp32-p4](https://github.com/SmartArduino/awesome-esp32-p4): a list of ESP32-P4 projects

## Credits and license

- MP3 decoding by [minimp3](https://github.com/lieff/minimp3) (CC0).
- AirPlay reception uses the RAOP component philippe44 wrote for [squeezelite-esp32](https://github.com/sle118/squeezelite-esp32) (MIT) and Apple's ALAC decoder (Apache-2.0), in the form adapted by [p4-speaker](https://github.com/aviralverma-8877/p4-speaker).
- UI by [LVGL](https://github.com/lvgl/lvgl) (MIT), font glyphs from Source Han Sans (SIL OFL 1.1).
- Feature ideas came from [Aurora Player](https://github.com/UNIZERSION/aurora-player), [ESP32-MiniWebRadio](https://github.com/schreibfaul1/ESP32-MiniWebRadio), [MusicStation](https://github.com/ralihachev/MusicStation), [Tab5Spotify](https://github.com/New-Kringster/Tab5Spotify), [tab5-apple-music](https://github.com/75davide75/tab5-apple-music) and [esp32-p4-webradio](https://github.com/dmatking/esp32-p4-webradio). None of their code is used.

Released under Apache-2.0. Third-party content is listed in [NOTICE](NOTICE). Only play music you have the right to play.

This project is not affiliated with or certified by Apple or Spotify. AirPlay, iPhone, AirPods and CarPlay are trademarks of Apple Inc. Spotify is a trademark of Spotify AB. The AirPlay receiver is a community implementation of the AirPlay 1 protocol and contains the key that open receivers share (see NOTICE). Assess that yourself before using it in a commercial product.
