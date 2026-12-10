# FruityFish

[![Ko-fi](https://img.shields.io/badge/Ko--fi-support%20me-FF5E5B?logo=ko-fi&logoColor=white)](https://ko-fi.com/nicksworks)

**Your Jellyfin music on the GTA VI car radio** (jailbroken PS5). It's its own station on the radio wheel, with your
album art on it.

It also comes with a phone app for [FruitBasket](https://github.com/hadobedo/FruitBasket): now playing, up next, your
library and a home screen widget.

<p align="center">
  <img src="docs/radio.jpg" alt="FruityFish on the radio wheel, with the track's album art" width="71%">
  <a href="https://github.com/hadobedo/FruitBasket"><img src="docs/phone.jpg" alt="FruityFish's phone app: now playing" width="23.6%"></a>
</p>

## How to use

1. Install FruityFish from [FruitBasket](https://github.com/hadobedo/FruitBasket) (Get Apps).
2. Put your server in `/data/fruityfish/jellyfin.txt` on the PS5 (over FTP):
   ```
   url=http://<your server>:8096
   api_key=<Jellyfin: Dashboard > API Keys > +>
   ```
3. Get in a car and tune to FruityFish. R2 / L2 skip, L3 shuffles.

The radio joins about a minute after the game starts (`attach_after=` in `/data/fruityfish/radio.txt`).

No FruitBasket? Send `fruityfish.elf` (from [Releases](../../releases/latest)) to port 9021 each time you start the
game. You get the radio, without the phone app.

Proper Jellyfin login (username and password) is coming.

## Build

Needs the [PS5 payload SDK](https://github.com/ps5-payload-dev/sdk), and Python 3 (numpy, Pillow) for the phone app.

```sh
git clone --recursive https://github.com/hadobedo/FruityFish
make              # the radio: fruityfish.elf
make -C phone     # the phone app
```

## Credits

- Based on [mastersword64](https://github.com/mastersword64)'s GTA6-FM radio research
- Made by [Nick's Works](https://x.com/Nicks_Works) (me!)

Not affiliated with Jellyfin or Rockstar Games. GPL-3.0. `src/third_party/` (see its README) is public domain / MIT:
stb_image and stb_vorbis (Sean Barrett), dr_mp3, dr_flac and dr_wav (David Reid).
