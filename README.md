<p align="center"><img src="docs/melodibox-lockup.svg" alt="Melodi Box" height="90"></p>

<p align="center"><img src="https://img.shields.io/badge/status-work%20in%20progress-orange" alt="Status: work in progress"></p>

# Melodi Box

**A screen-free music player for people who find screens hard.** Put a card in to play an album, turn the dial for volume, press it to pause. No screens, no menus, no passwords: just music and joy.

It's designed for people living with dementia or cognitive decline, and for people with learning disabilities: anyone for whom a phone or a music app has quietly become a barrier to something they love. It started at home, watching someone I love lose touch with music because screens got in the way.

> **Work in progress.** This is the firmware running on the current prototype. Playback works with Spotify and web radio on a Google smart speaker; setup still needs a technical helper, and the light strip and self-updating firmware are next. See [Status](#status).

More about the project, with a video and architecture diagram: **[zerofriction.work](https://zerofriction.work)**

## How it works

1. **A card is an album, playlist or radio station.** Each card is an NTAG NFC card with what to play written on it as plain text: a Spotify link like `spotify:album:…`, or `radio:` followed by a short station code or a stream URL. The artwork sticks out of the slot so it's easy to recognise.
2. **The box reads the card.** A PN532 reader picks up the card and reads its text the moment it's inserted.
3. **The music plays on the speaker you already have.**
   - **Spotify:** the box asks Spotify Connect to play the album on the speaker. If the speaker is asleep, it flips a SinricPro virtual switch that runs a smart-home routine to wake it, then keeps trying until the speaker is ready, for up to about 40 seconds.
   - **Web radio:** the box casts the station's stream straight to the speaker using Google Cast.
4. **One dial, one button.** Turn for volume (sent to the speaker over Google Cast once the dial stops), press to play or pause. Pause and resume work for both Spotify and radio.

## Hardware

| Part | Role |
| --- | --- |
| ESP32 | Microcontroller with Wi-Fi |
| PN532 NFC reader (I2C) | Reads the card's text |
| Rotary encoder with push button | Volume and play/pause |
| NTAG NFC cards | One per album, playlist or station |
| A Google smart speaker | Plays the music (Spotify Connect and Google Cast) |

### Pin map

| Signal | GPIO |
| --- | --- |
| PN532 SDA / SCL | 21 / 22 (default I2C) |
| PN532 reset | 32 |
| Encoder CLK / DT | 25 / 26 |
| Play/pause button | 27 |

## Getting started

1. Install the [Arduino IDE](https://www.arduino.cc/en/software) with the ESP32 board package.
2. Install these libraries: **Adafruit PN532**, **ArduinoJson**, **SinricPro** and **esp8266-google-home-notifier** (it supports the ESP32).
3. Create a Spotify app at [developer.spotify.com](https://developer.spotify.com), get a refresh token for the listener's account, and find the speaker's Spotify Connect device ID.
4. In [SinricPro](https://sinric.pro), create a virtual switch, and in Google Home create a routine that wakes the speaker when that switch turns on.
5. Copy `melodibox/secrets.example.h` to `melodibox/secrets.h` and fill in your values. `secrets.h` is git-ignored: never commit it.
6. Write each card's text with any NFC writing app, for example `spotify:album:4LH4d3cOWNNsVw41Gqt2kv` or `radio:bbcw`.
7. Open `melodibox/melodibox.ino`, select your ESP32 board and upload.

## Status

**Working:**
- Reading cards and routing them to Spotify or web radio
- Waking a sleeping speaker before playing Spotify
- Volume from the dial, and play/pause for both Spotify and radio
- Pre-mapped radio stations, plus any stream URL written on a card

**Next:**
- The light strip: start-up, connected and ready states, and track progress
- Setup from a phone, so Wi-Fi details don't need to be compiled in
- Self-updating firmware from this repository's releases (written, with certificate checks, but not enabled until it's been tested on the device)
- Certificate checks on the Spotify connections, which currently skip them (the speaker's local Google Cast connection uses its own self-signed certificate, so that one can't be checked the same way)
- Keeping the dial and button responsive while the speaker wakes up

## Security

No credentials live in the code. Wi-Fi, Spotify, SinricPro and the speaker's address come from a local `secrets.h` that is never committed.

## Licence

The code is released under the [MIT licence](LICENSE). The Melodi Box name, logo and images are not covered by it.

## Built with

Designed and built solo by [Juliano Marchese](https://zerofriction.work), with AI coding tools.
