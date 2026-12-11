# FruityMusic: notes for contributors and agents

Game: GTA VI PPSA38500 v01.002.001. Game facts and their evidence: [NOTES.md](NOTES.md). Control protocol:
[PROTOCOL.md](PROTOCOL.md).

## How it works

- The server transcodes each track to 48 kHz stereo PCM (WAV). FruityMusic writes that PCM into the decoded-audio
  ring of a station the game really streams (The Vault, unhidden on the wheel). The game does the rest: speakers,
  position, muffling, volume.
- Data writes, plus one 32-byte code cave that blanks the station's own song line (removed on `stop`).
- Controlled by the FruitBasket phone app over UDP 9112. On the wheel, with the station tuned or highlighted:
  R2 / L2 skip, L3 toggles shuffle. No overlay or menu.
- The wheel label shows FruityMusic, title, artist and the controls, and updates while the wheel is open. Album art
  goes on the station's wheel icon.
- One instance (UDP 9118). Data in `/data/fruitymusic` (moved from `/data/fruityfish`, else `/data/gta6-fm`, at start) (`jellyfin.txt`: `url`, `api_key`, optional `user`; `radio.log`).
- FruitBasket installs it as the `fruityfish_radio` payload (the 0.1 slug, kept: installs update in place) (`start: game`): phoned starts it once per game session.

## Layout

- `src/jellyfin/`: the Jellyfin client (config, auth, item lists, stream / image URLs, WAV reader). No game code.
- `src/radio/`: the game side (station, label, song-line cave, passthrough feed, wheel buttons, icon).
- `src/net/`: HTTP(S) on libSceHttp (from FruitBasket).
- `src/main.c`: player, queue, control protocol.
- `phone/`: the phone app and home screen widget (a FruitBasket app: `layout.py`, `app.c`). Slug `fruityfish` (kept from 0.1).
- `FruitBasket/`: submodule, the SDK the phone app builds against (`FRUITBASKET=<checkout>` to use another).
- `.github/workflows/build.yml`: CI; a `v*` tag publishes only `install-fruitymusic.elf` (the phone app with the
  radio included, FruitBasket app.mk INCLUDE_ELF / INCLUDE_JSON). `radio.json` is the radio package's app.json.

## Build

`make` (`fruitymusic.elf`), `make release` (`release/install-fruitymusic.elf`), `make -C phone` (the phone app). SDK: `PS5_PAYLOAD_SDK` or
`~/.local/opt/ps5-payload-sdk`. The name is set once: `NAME` / `APP_NAME` in the Makefile (default in
`src/config.h`).

## Rules

- No GTA6-FM code (mastersword64's code is unlicensed). Credit him; don't copy from it.
- Every game address goes in NOTES.md with its evidence from the binary.
- Never log the api_key.
