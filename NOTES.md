# Notes

FruityFish replaces the radio payload of GTA6-FM-jellyfin. That repo mixes our code with mastersword64's
unlicensed code, so this one is a rewrite. Our files carried over (same author): `passthru.c/.h`, `kwrap.c`,
`cover.c`'s BC7 encoder and tiling, and the JSON walker from `jellyfin.c`. `net.c/.h` come from FruitBasket.
The rest is new, written from our docs (`docs/game-radio.md`, `docs/radio-passthrough.md`) and the game binary.
No code, structure or comments were taken from `src/svc/*`, `stream.c`, `decoders.c`, `radio.c` or `game.c`.

## Credits

The radio idea and the original GTA6-FM research are by [mastersword64](https://github.com/mastersword64)
(GTA6-FM). FruityFish builds on that work and on ideas shared with him. None of his code is used here.

## Game facts (PPSA38500 v01.002.001, runtime VAs = RVA + 0x400000)

Re-derived from the game code, not from GTA6-FM's sources. Sources:
- `GTA6-FM-jellyfin/scratch/dump/eboot.bin`: our flat dump of the running image (0x400000..0xEBC8000);
- `~/.cache/tmp/gta6re/eboot.elf`: the decrypted ELF, base 0, byte-identical to the dump where no payload patched
  it;
- `GTA6-FM-jellyfin/scratch/hdump1`: our raw dump of the radio object (heap).

Tools: `tools/re/dasm.py`, `sweep.py`, plus scratch scripts for rip-relative xrefs.

**Correction (all of these were wrong in the first FruityFish build).** Our docs took the VI-Patch-derived
addresses as RVAs, but this code used them as VAs. Fixed to VA (+0x400000):

| what | was | VA now | evidence |
|---|---|---|---|
| time flags | 0xADB71AC | 0xB1B71AC | 85 rip refs to the VA, none to the old value |
| callback entry vtable | 0xA2EE5A8 | 0xA6EE5A8 | set at 0x4CFC24F |
| script contexts | 0xABC28B8 | 0xAFC28B8 | read at 0x14178CF |
| delegate vtable | 0xA2AD150 | 0xA6AD150 | set at 0x71EE4CF |
| pad 0 held | 0xE063660 | 0xE463660 | pad 0 at 0xE463630 (0x880F83B) |
| icon buckets / counts / pages | 0xE379C10 / 0xE377C00 / 0xE376C00 | 0xE779C10 / 0xE777C00 / 0xE776C00 | 0x101E3A8 |
| icon slots | 0xE76F230 | 0xEB6F230 | 0x4ADE62 |
| texture vtable | 0xA398C50 | 0xA798C50 | set at 0x1081D77 |
| event manager (live label) | 0xE7688E0 | 0xEB688E0 | 15 rip refs, e.g. 0x33ADC6A |
| label buffers / blank var | 0xE7C6CC0 / 0xE7C6D80 / 0xE7C6E78 | 0xEBC6CC0 / 0xEBC6D80 / 0xEBC6E78 | bss memsz ends at 0xEBC54E8 |
| song-line site / cave | 0x1B482B0 / 0x8F6B5A0 | 0x1F482B0 / 0x936B5A0 | function prologue, page padding |

The radio-object and passthrough addresses were already VAs (0xE0EC6C0: 357 rip refs; 0xE179E00: 198; 0xE133F80: 26).

### Facts, each with where it was found

The 8 facts restated from mastersword64's game.c in the first build:

1. **Station list at radio +0x40** (verified). Wheel rebuild in 0x6A9F280: `lea r14,[r15+0x40]` at 0x6A9FC10,
   with r15 = [0xE0EC6C0] (0x6A9F369). Also 0xB121A2 `mov rax,[rcx+rsi*8+0x40]`, rcx = [0xE0EC6C0].
2. **u32 count at radio +0x840** (verified). 0x6A9FC09 `movsxd r12,[r15+0x840]`; 0xB12190; 0x1243E17. The list
   +0x40..+0x840 has 256 slots, so the count is at most 256. **141..255 corrected to 141..256.** 141 = the count
   in our hdump1 radio dump (142 with GTA6-FM's Custom copy). It is a readiness heuristic, not a game constant.
3. **u16 UI row count at radio +0x10; icon key = u64 at row +8** (verified). 0x6ECFE20: `mov rdi,[0xE0EC6C0]`,
   `movzx edx,word [rdi+0x10]`, `mov rcx,[rdi+8]`, loop `cmp [rcx],esi` / `add rcx,0x18`. It copies the text key
   (+4), the icon key (+8, u64) and +0x10, with default text 0xA4CB4487 when no row matches.
4. **Station +0x368 = asset; asset +8 = u32 name hash** (verified). 0x1241D57 `mov rdi,[rdi+0x368]`, 0x1241D63
   `mov edi,[rdi+8]`, `cmp edi,eax` (find station by hash). Also 0x6A9FC32 `mov rax,[r15+0x368]`.
5. **Script function handles** (verified, with one detail fixed: the table starts at ctx +0x15A0).
   - Handle allocation 0x36DB790: handle = `0x80000000 | [ctx+0x17E8] << 28 | slot << 4` (0x36DB8A0..0x36DB8B2).
     The slot entry stores the pointer masked to 56 bits, plus flag bit 56 (`bzhi` 0x38, `bts` 0x38, at 0x36DB8F5).
   - Decode 0x137D8AC: table = `h & 0xF`, slot = `bextr h,4,16`. Entry = `[ctx+t*0x40+0x15A8] +
     slot*[ctx+t*0x40+0x15B4]`, value = `bzhi 56`. Table t = {+0x15A0 free list, +0x15A8 u64 base, +0x15B0 u32
     capacity, +0x15B4 u32 stride}.
   - Three context pointers at 0xAFC28B8, +8, +0x10 (read at 0x14178CF/0x14178FA/0x141790F). Each context is 0x3E80
     bytes (freed at 0x7232027).
   - Delegate: +8 = 0xA6AD150, +0x10 = 0, +0x18.. = its payload (0x71EE4CF..0x71EE4F9; also 0x139F06D). That the
     u32 at +0x18 is the function reference (0x0010A92E for the wheel) is from our live probe, not the binary.
6. **Callback entry {vtable, i32 kind, u32 thread, u32 handle, u32 id}** (verified). Constructor 0x4CFC1E0:
   vtable 0xA6EE5A8 at +0; +8 = kind argument (0x4CFC3EB); +0xC = thread +0x350 (0x4CFC3F8); +0x10 = function
   handle (0x4CFC3D5); +0x14 = id from global counter 0xAAB7A0C (0x4CFC3FB). It is appended to the holder's list
   {+0x10 u32 cap, +0x14 u32 count, +0x18 entries} (0x4CFC408..0x4CFC486). The radio's holder is radio +0xD78
   (`lea rdi,[r15+0xd78]` at 0x6A9F370), so the list is at **radio +0xD88** (verified). kind == 1 for the wheel:
   live probe.
7. **Icon entry bits and texture fields** (verified, VAs corrected).
   - Map lookup 0x101E2A0: bucket `[0xE779C10 + (key&0xFFF)*8]`, count `u16 [0xE777C00 + (key&0xFFF)*2]`, a binary
     search on `bzhi entry,41 == key>>23`. page = `(entry>>41)&0xFF` (`shr 0x29; movzx al`), off = `(entry>>49)*8`
     (`shr 0x31; shl 3`), object = `[[0xE776C00+page*8]] + off` (0x101E3A8..0x101E447).
   - Slot: `[0xEB6F230] + (u16 [obj+6] << 4)`, +0 = resource (0x4ADE5E..0x4ADE83).
   - Texture constructor 0x1081BD0: vtable 0xA798C50 at +0 (0x1081DA7). +0x38..+0x45 are copied from the
     descriptor (0x108206E): +0x38 u16 width, +0x3A u16 height (read together at 0x10820E5), +0x3E type, **+0x3F u8
     format** (0x10820B5). +0x18 = pixel memory (zeroed at 0x1082096, checked at 0x108268C). Format 0x62 is in the
     block-compressed set 0x5E..0x63 (`bt 0x7800003F` at 0x1081FF4). That it is BC7 comes from our decode of the
     game's icon.
8. **Finding the game** (verified, not a game-code fact). Process `eboot.bin`: core dump name
   `prosperocore-…-eboot.bin` (FruitBasket/scratch/dumps). Title id `PPSA38500` occurs in that core. The
   `sceKernelGetAppInfo` layout is the SDK's `samples/ps/main.c`.

The rest:

- **[0xE0EC6C0] = radio object** (verified): 357 rip refs, e.g. 0x6A9F369, 0xB12189.
- **+0x978 list changed** (verified): 0x6A9FD29 `cmp byte [r15+0x978],1` -> qsort (0x6A9FD49) -> cleared (0x6A9FD55).
  **+0x964 = wheel count** (0x6A9FD4E).
- **Asset flags u32 at asset +1** (verified): 0x6A9FC39 `mov eax,[rax+1]`; hidden when `(f&0xC)==4` or
  `(f&0x30)==0x10` (0x6A9FC3E..0x6A9FC4E), so bit 0x4 with bit 0x8 clear hides it.
- **+0x1008 radio active** (verified): `mov [rbx+0x1008],al` at 0x6C8BDE, al = 0x6C7FC0(radio), every frame.
- **+0xF68 tuned station** (data only): no code site found (radio code reaches it through `this`). Our hdump1 dump:
  +0xF68 = list[7] while station 7 played, +0x1008 = 1.
- **+0xA20/+0xA28 owner/record pairs** (verified): 0x491AF90 `lea r14,[r15+rax+0xa20]` with rax = i*0x10; 0x491D6FF
  `cmp [r12+rax+0xa20],rbx` / `mov rcx,[r12+rax+0xa28]`.
- **Passthrough chain** (verified, `passthru.c`):
  - record +0x48 = streaming slot: read at 0x491DAF1 in 0x491DA30 (record = 4th argument, r15 = rcx);
  - slots [0xE179E00], stride 0x870: 0x493F15 / 0x493F1C;
  - player pool: base [0xE133F80] (0xAD8257) and u32 stride [0xE133F8C] (0xAD8266) in the free-by-index function
    0xAD8250; u32 count [0xE133F88] in the loop at 0xEDA1D5;
  - stream player: constructor 0xAD8470 sets vtable 0xA795598 (0xAD8495), +0x60 decoder (0xAD8498), +0x68 s16 slot
    index (0xAD84A5, reset to 0xFFFF at 0xAD84D6); +0x78 u16 channels at 0xEF339B (samples = seconds * rate
    [+0xBC] * channels [+0x78]);
  - decoder commit 0xB8AB13..0xB8AB40: +0x134 header present, +0x138 header, header +4 = (w + n) % [d+0x10C] +
    header +0xC, header +8 += n; ring base +0x100 at 0xB8AC35. Ring size 30,720 and commit cadence: our docs'
    live probes.
- **Radio mix gain** (`game_radio_duck`, PS5 code and local 1.0.2.1 `audio.rpf` metadata):
  - `audio.rpf` category metadata at archive offset `0x35000` puts `0x9B60B77E` under `radio` (`0x6E24E5B7`).
    That branch's default volume is +2 dB, with −9 dB for radio, 0 dB for music, −3 dB for the music slider and
    −7 dB for the root. Mixer metadata at `0x60000` includes gain overrides on both radio categories. For example,
    `0xA3EB1E5D` lowers `radio` by 6 dB with 250 ms in and 1700 ms out. Named gameplay triggers are unverified.
  - `0x3CC3EAB..0x3CC3ED9` resolves `0x9B60B77E` and stores its category pointer at `[0xB1A5E90]`.
    Category +0xD4 is the hash (`0x16D94FB`), +0x108 the s16 parent index (`0x59007B`), and +0x10A the s16
    category index (`0x16D95C5`). The category array capacity is `[0xEB99768]` (`0x3BC9B9E`). `0x5900AF..0x5900C8`
    combines the parent and local dB and stores the result at `[0xE1548D0] + index * 0x70`. Radio readers add that
    dB to the sound's level at `0x13135B4..0x13135C7` and `0x2C16131..0x2C16144`, downstream of the decoder PCM.
  - The settings mix scene at `[0xB2767B8]` has 16 pairs starting at +0xD8 (`0x1EC445F..0x1EC44D0`, first pointer
    is the patch). Its Media variable `0xC63CEFF9` is written at `0x1ECEE3B` and matches patch asset +0x19
    (`0x113B40E..0x113B42D`, asset pointer at patch +0x20, `0x4DFE8FB`). The metadata patch `0xC38A5C4D` applies
    this variable to `radio`. Patch +0x14 is the override count, +0x18 the entries (stride 0x68, pointer first,
    `0x113821C..0x113825B`). The modifier stores the category index at +0x92 (`0x331BCC1`) and the mixer slot at
    +0x8C. The modifier pool capacity is pool +0x20 (`0x331BB54`). The first float at `[[0xE1B0408]+8] + slot * 0x24`
    is its linear gain (`0x113825B`). The mixer
    multiplies mode-0 modifiers before converting their product to dB (`0x31DDEAE..0x31DDED3`, `0x31DE04D..0x31DE0F0`).
    Dividing out Media's modifier leaves the attenuation for the speaker service to apply on top of its volume settings.
- **On-foot headphone mix** (`game_foot_mix`, PS5 code and live memory):
  - The ped emitter update `0x978E40` posts the priority-10 OFF request when the item lookup at `0x978F47`
    finds no `headphones` (`0xBCC9A791`). Its owner is stored at emitter `+0x3F4` (`0x9793B4`) and reset to −1 on
    finding the item (`0x9794A0`). The game copies the winning power entry from `+0x2B8` to `+0x200`
    (`0x1242831..0x124285A`, `0x12429B8..0x12429E7`), with its owner at `+0x208`, and sets the on byte at
    `+0x3D7` (`0x124339E..0x12433B5`). Our priority-11 request can turn it on without the item.
  - `0x979146` tests the on byte. `0x979660` calls `0x4914E20` to check the emitter belongs to the local player.
    If both pass, the game starts scene `0xD6AF52A2` at `0x9796A0` (fallback `0xA1E0FC27` at `0x9796E5`) and
    stores the handle at emitter `+0x3E8`. The scene hash is stored at handle `+0x3A4` by `0x3ECA7DB`. This
    path checks power and the local player. The station request and `HeadphoneType` wheel gate do not set the scene.
    The false branch goes to `0x979153`; `0x97970B` stops the scene and `0x979710` clears its handle.
  - Live on PS5 with the headphones item and Vice City FM playing, emitter `+0x3E8` held scene `0xD6AF52A2`.
    Its second primary patch (`scene+0xE8`) had live modifiers on `speech` (`0x09BBF7C4`, index 189) and `guns`
    (`0xD326794E`, index 174). Their resolved low-pass cutoffs were 2,000 Hz and 600 Hz. The mixed category gain
    is at `[0xE1548D0] + index * 0x70`, and its u16 low-pass cutoff is at +0x6A (`0x590170..0x5901AD`). To check
    the category hash at +0xD4, use category pool `[0xE1698C8]`, base at pool +0x10 and stride at pool +0x28
    (`0x16D95AA..0x16D95C5`). The local desktop `audio.rpf` dump has different patch contents for this scene.
  - The hook replaces only the call at `0x979660`. For our forced power without the item, or our own station
    playing through the speaker service, it takes that same stop branch. Emitter `+0x1C0` is the playing station
    (`0x1243BC5` compares it with the requested station). Game stations with headphones equipped use the stock mix.
- **Station +0x20..+0x38 = track objects** (data only): hdump1, station 0x10300a02d0 (= radio +0xF68): its track
  +0x20 = 0x11514c7090 owns two radio +0xA20 pairs. No code site found.
- **The Vault = 0x914C61B6** (data): our station dump (st1) and the RageForge catalog.
- **Wheel open** (VA corrected): u16 [0xB1B71AC] is rebuilt every frame in 0x152C790. Bit 0x04 is written at
  0x152D50F..0x152D515 from three conditions, one of them map [0xD036080] key 0xA69693E6 != 0. That bit 0x04 means
  "a wheel is open" and that [0xB1B71AD] != 0 means "paused" is from our live probes.
- **Pad** (verified, VA corrected): pad objects 0xE463630 + n*0x5C0 (0x880F83B..), updated by 0x88123B0. Held word
  +0x30 = `rol16(b & 0xFFFC, 8) | (b>>12 & 0x100) | (b&2)<<8 | hi16` from scePadReadState buttons (0x881262B..0x881265D).
  Sony L2 0x100 -> 0x1, R2 0x200 -> 0x2, L3 0x2 -> 0x200. Previous held at +0x34 (0x8812546).
- **Text lookup** (new, for the label): 0x236B340 (key in esi; the wheel calls it at 0x4911A3D). With the default
  dictionary argument it walks the order list [0xEB6B318] (u32 count [0xEB6B314], last first; hi 32 bits = set
  index) -> set `[[0xEB6B2F8] + i*8]` {+4 u32 n, +8 entries of 8 B, +4 = u32 id} -> handle `((id - [0xEB6B208]) &
  0x3FFFFF) | ([0xEB6B20C]&0x3F) << 22` (0x236B5C2..0x236B60C) -> 0x8FE9B30. 0x8FE9B30: idx < u32 [0xEB6B244],
  bit idx of [0xEB6B258], object `[[ [0xEB6B238] + idx*u32 [0xEB6B240] ]]` = {u32 capacity, u64 groups}. Groups
  are 0x110 B: 16 control bytes (hash & 0x7F, 0x80 empty), 16 entries {u32 hash, u32, u64 value};
  group = (hash>>7) & (cap-1). The value is the text object.
- **Text object** (new): vtable 0xA7B7D20 = {0x8FCDBA0 frees [obj+8], 0x8FCDBB0 frees [obj+8] and obj,
  0x8FCDBE0 returns [obj+8]}. So the label must point back at the game's own string before we stop.
- **Song line** (new, VA corrected): 0x1F482B0 = "current track of a station" (rdi = station; walks +0x14 count /
  +0x18 track objects, type `+0x90 & 0x1F == 1`, state +0x54). Original prologue `55 48 89 e5 41 56 53`
  (eboot.elf RVA 0x1B482B0). The code segment ends at VA 0x93692DC; 0x936B5A0 is page padding.
- **Event manager** (VA corrected): [0xEB688E0] +0x30 u32 group count, +0x38 groups of 0x210 B (16 control bytes +
  16 entries of 0x20, u32 key at +0), probed in 0x33AE110 (0x33AE513..0x33AE57D). Queue entry {cap +8, count +0xC,
  head +0x10, tail +0x14, ring +0x18}, the 24-byte event and the ids 0x2C790E9C / 0x984750E7 / 0x25F3C684 are from
  our docs (live use), not re-derived.

## Restored (compared with the first FruityFish build)

- **Wheel label** `APP_NAME~n~title~n~artist~n~~n~controls`, with the game's glyphs `~INPUT_SCRIPT_LT~`, `_RT~`,
  `_LS~` (strings present in the binary). No name-capture cave: The Vault's own name text object is found with the
  text lookup above, from its UI row's text key, by plain reads. Its string pointer is switched between two 192-byte
  buffers in the bss slack. The original pointer is saved (in memory and in `label.txt` with the pid, so a restarted
  payload can restore it) and put back on `stop`. The label is checked every second and re-found if the game
  rebuilt the object. The name changes everywhere The Vault's name shows.
- **Live label**: our event-queue method from GTA6-FM-jellyfin (hadobedo commits c531b27, a6ff43c), VAs fixed.
- **Song-line blank**: our cave (from GTA6-FM-jellyfin st_blank, hadobedo commit 3b92a62), extended. On the
  original prologue the cave runs the 7 displaced bytes and jumps back to +7. The site is patched with one 8-byte
  write (`jmp cave; nop; nop` + the original 8th byte). On a site another payload already jumped, it chains as before.
  The cave is removed on `stop`. Code pages are written with the SDK's `kernel_get/set_vmem_protection` (+RW, keep
  X, restore), wrapped by kwrap's mutex.
- **R2 / L2 / L3 when not tuned**: the wheel counts as on our station when it is tuned **or** the wheel's newest
  "station focused" event in its queue points at our wheel index (our live-label reader). The trigger tap/hold
  logic is ours from GTA6-FM-jellyfin (commit 3db678f).

## Dropped (compared with GTA6-FM-jellyfin)

- Local files, USB folders, `stations.txt`, internet radio, ICY titles, and every local decoder (mp3/flac/ogg/wav):
  the server transcodes.
- ShellUI speaker output, `src/svc/*`, the service injection, ports 9110/9119, `output=speaker`.
- The "Custom" station clone, the skip cave, the radio-off cave, the name-capture cave, VI-Patch / MVFG coexistence
  (except that the song-line cave chains onto a jmp it finds).
- Vehicle detection (ECS), `mode=car|always` (accepted, no effect), the L3 + D-pad pad combos.
- Any overlay or menu of our own. The phone app / widget in FruitBasket (`apps/jellyfin`, [PROTOCOL.md](PROTOCOL.md))
  is the main control surface; the wheel label and buttons are extras.
- Volume: stored and reported, not applied (it wasn't applied in radio output before either).

## Changed

- HTTP: libSceHttp (FruitBasket's net.c) instead of raw sockets with our own DNS. `https://` server URLs now
  work (encrypted, not verified). The api key goes in the `Authorization` header, never in URLs or logs.
- Audio endpoint: `/Audio/<id>/stream.wav?static=false&container=wav&audioCodec=pcm_s16le&audioSampleRate=48000&audioChannels=2`.
  Any 16-bit PCM WAV is accepted. Other rates and mono are converted (linear), and the pipe-style 0xFFFFFFFF sizes are ignored.
- Album art uses the `AlbumId` from the item list (no second `/Items?ids=` request).
- The payload exits when the game process is gone (checked every 5 s). The port 9118 lock is freed for the next
  game's copy. Before, it stayed attached to a dead pid.
- With no config or an unreachable server it keeps running (`np` shows 0 tracks, `reload` retries). Before, it exited.
- The label uses The Vault's own text key; the UI row is no longer edited (GTA6-FM-jellyfin pointed it at Mud
  Club's key for the capture cave).

## Open questions

- Does every Jellyfin version accept `audioCodec=pcm_s16le` + `container=wav` on the progressive stream endpoint?
  (ffmpeg is passed the codec name, so it should.) The fallback would be the universal endpoint
  (`/Audio/<id>/universal?Container=wav&TranscodingContainer=wav&AudioCodec=pcm_s16le&...`) or dr_mp3 on `stream.mp3`.
- A long pause holds the HTTP connection open without reading. Will Jellyfin kill the transcode? Then resume
  plays what is buffered (~0.8 s) and skips to the next track.
- Bandwidth: 1.5 Mbit/s per track (PCM) instead of 192 kbit/s MP3. Fine on a LAN, maybe not remotely.
- Should `stop` hide The Vault again? It stays on the wheel (as before).
- The data folder is `/data/fruityfish` (`/data/gta6-fm` before 0.1: moved at start).
- If the payload dies without `stop`, The Vault's text object keeps pointing at the bss buffer. Should the game
  unload that dictionary, its destructor would free a non-heap pointer. GTA6-FM-jellyfin had the same exposure.
  A new run restores the pointer from `label.txt` (same pid) on `stop`.
- 0x236B340's override map ([0xEB6B360], used when its 3rd argument is 0) is not followed. The wheel passes 1.

## Untested (nothing has run on the console)

Everything that touches the console: libSceHttp use from this payload (connection pool sizes, timeouts, two
threads fetching at once), the WAV stream from a real Jellyfin server, the station setup, the text lookup and
label, the song-line cave and `kernel_set_vmem_protection` on the game's code pages, the live label, the wheel
buttons (tuned and highlighted), the icon, and the game-exit detection. The first build could not have shown the
icon or read the wheel buttons (wrong VAs). Host-tested: the JSON walker (escapes, surrogate pairs, nested
values, bare arrays), the WAV reader / resampler (48 kHz stereo, 44.1 kHz mono, an ffmpeg pipe header with a LIST
chunk) against a stub network layer, and the label text (UTF-8 and `~token~`-safe cuts, `~` in titles).
