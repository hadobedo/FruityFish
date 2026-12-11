# FruityMusic

<p align="center">
  <img src="docs/readme/banner.jpg" alt="FruityMusic: Now Playing and Library on the GTA VI phone" width="100%">
</p>

[![Ko-fi](https://img.shields.io/badge/Ko--fi-support%20me-FF5E5B?logo=ko-fi&logoColor=white)](https://ko-fi.com/nicksworks)

**Your music on the GTA VI radio** (jailbroken PS5), from Jellyfin, Plex, or files on the console or a USB drive.
It's its own station on the radio wheel, with your album art, plus a phone app for
[FruitBasket](https://github.com/hadobedo/FruitBasket).

- Plays in vehicles and on foot, on the TV, the controller speaker or both
- Changes the game's own stations from the phone too
- Same loudness as the game's stations, with separate TV and controller volume

<p align="center">
  <img src="docs/readme/station.jpg" alt="A game station playing, changed from the phone" width="32%">
  <img src="docs/readme/upnext.jpg" alt="Up Next" width="32%">
  <img src="docs/readme/settings.jpg" alt="Settings: where the music plays, controller delay and volume" width="32%">
</p>

## How to use

1. Install FruityMusic from FruitBasket's Get Apps.
2. In the phone app, go to Library > Music sources > Sign in & manage. For local files, put MP3, FLAC, WAV or Ogg in
   `/data/fruitymusic/music/` or a `music/` folder on a USB drive.
3. Tune the radio to FruityMusic, or press Play on the phone. With the radio wheel open, R2 / L2 skip and L3 shuffles.

The radio joins about a minute after the game starts. No FruitBasket store access? Send `install-fruitymusic.elf`
from [Releases](../../releases/latest) to port 9021 once.

## Build

Needs the [PS5 payload SDK](https://github.com/ps5-payload-dev/sdk) and Python 3 (numpy, Pillow).

```sh
git clone --recursive https://github.com/hadobedo/FruityMusic
make release      # release/install-fruitymusic.elf: the radio and the phone app in one installer
```

## Credits

- Based on [mastersword64](https://github.com/mastersword64)'s [GTA6-FM](https://github.com/mastersword64/GTA6-FM)
  radio research, which is also where the USB drive idea comes from
- Made by [Nick's Works](https://x.com/Nicks_Works) (me!)

Not affiliated with Jellyfin, Plex or Rockstar Games. GPL-3.0. `src/third_party/` is public domain / MIT
(stb_image, stb_vorbis, dr_mp3, dr_flac, dr_wav).
