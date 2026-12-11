# FruityMusic

<p align="center">
  <img src="docs/readme/banner.jpg" alt="FruityMusic: Now Playing and Library on the GTA VI phone" width="100%">
</p>

[![Ko-fi](https://img.shields.io/badge/Ko--fi-support%20me-FF5E5B?logo=ko-fi&logoColor=white)](https://ko-fi.com/nicksworks)

**Your music on the GTA VI radio** (jailbroken PS5): Jellyfin, Plex, or files on the console or a USB drive. It's its
own station on the radio wheel, with your album art on it.

It also comes with a phone app for [FruitBasket](https://github.com/hadobedo/FruitBasket): now playing, up next, your
library, the game's stations and a home screen widget.

<p align="center">
  <img src="docs/radio.jpg" alt="FruityMusic on the radio wheel, with the track's album art" width="71%">
  <a href="https://github.com/hadobedo/FruitBasket"><img src="docs/phone.jpg" alt="FruityMusic's phone app: now playing" width="23.6%"></a>
</p>

## What it does

- Plays your music as a station on the radio wheel, in vehicles and on foot (no headphones needed)
- Dialogue and gunshots stay clear while it plays on foot. The game's headphones muffle is a switch in Settings if you
  want it
- Plays on the TV, the controller speaker or both. In a vehicle the controller can play along with the car radio
- Changes the game's own stations from the phone, too
- Plays your music at the same loudness as the game's stations
- Separate TV and controller volume, and optionally separate on-foot and vehicle volume
- Set On foot or In a vehicle to Off and it pauses there

<p align="center">
  <img src="docs/readme/station.jpg" alt="A game station playing, changed from the phone" width="32%">
  <img src="docs/readme/upnext.jpg" alt="Up Next" width="32%">
  <img src="docs/readme/settings.jpg" alt="Settings: where the music plays, controller delay and volume" width="32%">
</p>

## How to use

1. Install FruityMusic from [FruitBasket](https://github.com/hadobedo/FruitBasket) 0.2.0 or later (Get Apps).
2. In the phone app: Library > Music sources > Sign in & manage (opens the PS5 browser).
   - Jellyfin: server, user and password.
   - Plex: enter the code shown at plex.tv/link, or a server address and token.
   - Local files: MP3, FLAC, WAV or Ogg in `/data/fruitymusic/music/` (FTP), or in a `music/` folder on a USB drive.
3. Tune the radio to FruityMusic, or press Play in the phone app. It starts paused until you do.
   With the radio wheel open, R2 / L2 skip and L3 shuffles.

The radio joins about a minute after the game starts (`attach_after=` in `/data/fruitymusic/radio.txt`).

Installing offline? Install [FruitBasket](https://github.com/hadobedo/FruitBasket) first, then send
`install-fruitymusic.elf` from [Releases](../../releases/latest) to port 9021. You only need to do this once;
FruitBasket should start the radio with each game.

Coming from FruityFish? Your settings carry over.

## Build

Needs the [PS5 payload SDK](https://github.com/ps5-payload-dev/sdk), and Python 3 (numpy, Pillow) for the phone app.

```sh
git clone --recursive https://github.com/hadobedo/FruityMusic
make              # the radio: fruitymusic.elf
make -C phone     # the phone app
make release      # release/install-fruitymusic.elf: the phone app and the radio in one installer
```

Attach only that installer to a release. Keep `radio.json`'s version and the version in
[`phone/layout.py`](phone/layout.py) in step with the release tag. Radio launch settings live in
[`radio.json`](radio.json); the phone app keeps its `fruityfish_radio` dependency.

## Credits

- Based on [mastersword64](https://github.com/mastersword64)'s [GTA6-FM](https://github.com/mastersword64/GTA6-FM)
  radio research, which is also where the idea of playing from a USB drive comes from
- Made by [Nick's Works](https://x.com/Nicks_Works) (me!)

Not affiliated with Jellyfin, Plex or Rockstar Games. GPL-3.0. `src/third_party/` (see its README) is public domain / MIT:
stb_image and stb_vorbis (Sean Barrett), dr_mp3, dr_flac and dr_wav (David Reid).
