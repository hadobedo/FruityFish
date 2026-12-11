# Control protocol

The interface the FruityMusic phone app (`phone/app.c`, slug `fruityfish`) uses. FruityMusic keeps it byte for byte
compatible with the GTA6-FM-jellyfin radio it replaces.

## Transport

- **Control:** UDP, bound to `0.0.0.0:9112`. If 9112 is taken, `9122` is used instead (the phone app does not know
  about the fallback). the phone app sends to `127.0.0.1:9112`.
- One command per datagram, no terminator needed (trailing `\r` / `\n` are stripped). Max 127 bytes, except `login` below.
- Commands are matched by **prefix** (`next`, `nextxyz` and `next 3` are all `next`).
- Queries are answered with one datagram to the sender's address and port. Other commands get no reply.
- **File fallback:** `/data/fruitymusic/cmd.txt`, checked every 0.5 s. Its first line is run as one command, then the
  file is deleted. Queries in it get no reply.
- **Single instance:** UDP `127.0.0.1:9118`. A copy that can't bind it posts a notification and exits.

## Queries (reply sent)

| Command | Reply |
|---|---|
| `np` | `<elapsed s> <length s> <playing\|paused> <cur>/<n> vol <v> sh <0\|1> q <queued> <artist - title>` |
| `status` | `<playing\|paused> <cur>/<n> vol <v> mode <car\|always> <artist - title>` |
| `upnext <off> <n>` | `<total>` then, per entry, `\n<q\|o><index> <secs>\t<artist - title>` (`<secs>`: the length, 0 = unknown) |
| `lib <off> <n>` | `<total>` then, per track, `\no<index> <secs>\t<artist - title>` |
| `jf` | `ok <username>@<server>` or `error <reason>` for the latest Jellyfin load or sign-in attempt |
| `src` | one line per source: `<id>\t<on 0/1>\t<tracks, -1 = not loaded>\t<status>`; ids `jellyfin`, `plex`, `local` |
| `srcon <id>` / `srcoff <id>` | `ok` or `err source`: turn a source on or off in `sources=` (send `reload` to apply) |
| `srcctl plex pin` | `code <XXXX>` to enter at plex.tv/link, or `err <reason>` |
| `srcctl plex poll` | `wait`, `ok <server name>` (the library reloads) or `err <reason>`. Poll every 2–3 s after `pin` |
| `albums <off> <n> [<artist>]` | `<total>`, then `a<album>\t<name>\t<artist · n tracks>` lines (all albums by name, or one artist's) |
| `artists <off> <n>` | `<total>`, then `r<artist>\t<name>\t<n albums · n tracks>` lines |
| `album <album> <off> <n>` | `<total>`, then `t<k> <track> <secs>\t<title>\t<no · artist>` lines (k: its place in the album) |
| `srcctl plex forget` | `ok`: drops the Plex server and token (the library reloads) |
| `spk` | `foot <0\|1> out <tv\|pad\|both> padcar <0\|1\|2> vol <0..100> sync <ms> svc <0\|1> carlead <ms> pocket <0\|1> mode <0\|1\|2> radio <-1\|0\|1> veh <0\|1> media <-1..10> split <0\|1> mf <n> mc <n> overall <-1..10> pad <0..10> psvc <0\|1>`: speaker settings; mode 0 game radio only, 1 on foot, 2 the car's copy to the controller. `media` / `overall`: the game's levels (-1 unknown); `mf` / `mc`: the on-foot / vehicle levels; `pad`: the controller level; `psvc` 1: the service can set it (v7) |
| `gs` | the game station playing: `<elapsed ms> <length ms> <station>\t<title>\t<artist>`, `S <station>` (stopped with `radiostop`), or `-` |
| `diag` | free-form multi-line text for people (not parsed by the phone app) |

- `np`: elapsed and length are `-1` when the length is unknown. `cur` is 1-based (0 with an empty library).
  The phone app parses it with `"%d %d %15s %d/%d vol %d sh %d q %d %n"` and takes the rest as the title. It falls back to
  `status` if `np` fails.
- `upnext`: the queue first (`q<j>`, j = queue position, for `playq`), then the play order after the current
  track (`o<i>`, i = track index, for `play`). `total` = queue length + (n - 1).
- `lib`: every track in library order (`o<i>`).
- `n` is capped at 12. Each title is cut to 63 bytes (possibly mid UTF-8 sequence, as before). A reply is at
  most 1,399 bytes.
- Tabs and newlines in titles are replaced by spaces. The title is `Artist - Title`, or just `Name` when the
  item has no artist. The phone app splits on the first ` - `.

## Commands (no reply)

| Command | Effect |
|---|---|
| `next` / `prev` | skip. `prev` steps back in the play order (from a queued track: back to the order's track) |
| `play <i>` | play track i now; the order continues from it |
| `playq <j>` | play queue entry j now; entries before it are dropped |
| `enqueue <i>` | add track i to the queue (max 64), with a notification |
| `shuffle` | toggle shuffle, reshuffle (the playing track stays), save `shuffle=` to radio.txt |
| `pause` / `resume` | pause: our queue is held and the on-foot radio goes off. On a game station they act as `radiostop` / `radioplay`. The radio starts paused and plays when the game's radio is tuned to our station |
| `radiostop` / `radioplay` | turn the game station off (on foot or the vehicle's) / on again |
| `overall <0..10>` | the game's Overall level (the TV) |
| `padvol <0..10>` | the controller's own level (speaker service v7, loaded with no game running) |
| `split on\|off` / `mediafoot <0..10>` / `mediacar <0..10>` | separate on-foot / vehicle levels of the game's Media |
| `autolevel on\|off` / `ourgain <dB>` | level our music to the game stations' loudness (default on) / a fixed trim |
| `vol<N>` / `vol <N>` | stores N (the phone app sends 0..200 in steps of 10). Reported in `np` / `status`; **no audible effect**: the game's radio volume applies (same as the old radio in radio-output mode) |
| `mode car\|always` | stored and reported; no effect |
| `reload` | fetch the library again; the playing track and the queue are kept (matched by item id) |
| `login <url>\t<username>\t<password>` | sign in, save the token, and replace the library and queue on success |
| `playalbum <album> <k>` | play the album's track k; the rest of the album replaces the queue |
| `enqueuealbum <album>` | add the whole album to the queue |
| `login plex <url>\t<token>` | use a Plex server by address and `X-Plex-Token` (saved to `plex.txt`) |
| `foot [on\|off]` / `pocket [on\|off]` | play on foot (one setting: `pocket` = `foot`); no argument toggles |
| `footout tv\|pad\|both` | on foot: the TV, the controller speaker or both |
| `footvol <0..100>` | on-foot volume |
| `padcar off\|on\|only` | in a car: the TV, TV + controller, controller only (the TV muted) |
| `sync <ms>` / `carlead <ms>` / `ourlead <ms>` | controller delay against the TV (-500..500) |
| `stop` | stop and exit (also accepted while waiting for the game, so a new copy can take over) |

Diagnostics (no reply, results in `radio.log` or files): `voices <s>` every stream player that plays for s seconds;
`streams` the radio's streams; `trackinfo` the tuned station's tracks; `peek <hex addr> <n>` n qwords of game memory;
`capture` 20 s of the car copy to `carcopy.wav`; `pcap` 10 s of the controller mix, `pc_master.wav` / `pc_mix.wav`.

Unknown commands are ignored.

Send `login` from `127.0.0.1` with literal tabs between fields. URL, username and password may be up to 255, 127
and 511 UTF-8 bytes respectively. Use `jf` to check the result after the server and library have responded. The
command is accepted over UDP only.

## Files (`/data/fruitymusic/`)

| File | |
|---|---|
| `jellyfin.txt` | `url=`, `username=` and `password=` for initial sign-in. FruityMusic saves `token=` and removes `password=` after authentication. API key setup still uses `api_key=` and optional `user=`. Library filters are `playlist=`, `parent_id=`, `genre=` and `limit=`. |
| `plex.txt` | `url=`, `token=`, `client=` (this console's Plex client id), `server=`, `section=` (one library by name or key), `limit=` |
| `music/` | local files (MP3, FLAC, WAV, Ogg), any depth. Also read: `/mnt/usb0..7/music/`, `/mnt/usb0..7/radio/`, `/data/gta6-fm/` (top folder only) |
| `radio.txt` | `sources=` (enabled sources in library order, default `jellyfin,plex,local`), `shuffle=`, `track_notify=`, `station=vault\|tuned`, `split_volume=`, `media_foot=`, `media_car=`, `pad_volume=`, `auto_level=`, `our_gain_db=` (template written if missing; old keys tolerated) |
| `radio.log` | log, truncated at start. Jellyfin credentials are omitted |
| `nowplaying.txt` | the current `artist - title`, cut to 30 bytes |
| `cmd.txt` | command file fallback (see above) |
| sources page | `http://127.0.0.1:9114/` (loopback only): a card per source. `GET /src` = the `src` reply; `POST /toggle` (`id=`, `on=`); `POST /login` (Jellyfin `url=`, `user=`, `pass=`); `POST /plex/login` (`url=`, `token=`); `POST /plex/pin\|poll\|forget` = the `srcctl plex` replies; `POST /rescan`; `GET /status` = `wait` or the last sign-in's result. Opened in the PS5 browser by the phone app |
| `vault_icon.bin` | the game's own wheel icon (64 KB BC7), saved the first time, restored on `stop` |

Set `headphone_muffle=1` in `radio.txt` to keep the game's muffling while your music plays with in-game headphones equipped. The default is `0`.

FruitBasket installs the ELF itself as `/data/fruitbasket/apps/fruityfish_radio/app.elf` (slug `fruityfish_radio`, kept from 0.1 so installs update in place, started once
per game process). FruityMusic does not write to that folder.

## Cover art on the FruityMusic card

The FruityMusic card shows the game texture `audio_mix_the_vault`. FruityMusic paints each track's cover into that texture
(BC7, 256x256), so the card and the radio wheel show the same picture. There is no file involved.
