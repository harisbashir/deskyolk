# DeskYolk protocol v1

The seam between the board and any companion. The firmware parser lives in
`firmware/lib/core/protocol.{h,cpp}`; the Windows companion mirrors it in
`companion/src/DeskYolk.Protocol`. Change both together and bump `v` for
breaking changes.

## Transports

| Transport | Address | Framing |
|---|---|---|
| Wi-Fi | `ws://deskyolk.local:81/ws` (mDNS service `_deskyolk._tcp`, TXT `v=1`) | WebSocket text frames (JSON) and binary frames |
| USB serial | CH340, 921600 baud | One JSON object per line (`\n`). Binary frames travel as base64 chunks (see below) |

The companion prefers USB when the board's CH340 port is present and the board
answers on it, and falls back to Wi-Fi otherwise. While on Wi-Fi it moves to
USB once each time the cable is plugged in.

The board accepts one authenticated client at a time. A second client gets
`{"t":"error","code":"busy"}` and is closed.

## Envelope

Every text frame is a JSON object with a string `t` (type). Unknown types
are ignored by the receiver (the board replies `bad_message`). Unknown
fields are ignored. Strings longer than the field size are cut at a UTF-8
boundary. Missing numbers take the default listed below.

Each message must arrive as a single WebSocket frame: at most 4096 bytes
for text and 18437 bytes (5-byte header + 18432) for binary. Larger or
fragmented messages are dropped. Over serial a line is at most 4096 bytes,
and the board ignores any line that does not start with `{` (its log
output shares the port).

## Session

```
board                                   companion
  |-- hello {v, fw, nonce, paired} -------->|
  |<------- hello {v, client, ver} ---------|
  |<------- auth {mac} ---------------------|   (has a stored key)
  |-- auth_ok ------------------------------>|
  |<------- stats / media / apps / config --|
  |-- cmd / state -------------------------->|
```

Until `auth_ok` (or `paired`) the board accepts only `hello`, `auth`,
`pair_request` and `pair_confirm`. Anything else gets
`{"t":"error","code":"unauthorized"}` and is not acted on.

### hello (board → companion)

Sent as soon as the client connects. `nonce` is 32 random hex characters,
new for every connection.

```json
{"t":"hello","v":1,"fw":"0.1.0","nonce":"9f2c4b7e01d35a68c0e4f1a2b3c4d5e6","paired":true}
```

### hello (companion → board)

`v` defaults to 1. A higher `v` is accepted; the board answers with its own
`v` and the companion must fall back to it.

```json
{"t":"hello","v":1,"client":"DeskYolk Windows","ver":"0.1.0"}
```

### auth (companion → board)

`mac` = lowercase hex of HMAC-SHA256(key, board_nonce ‖ `"deskbuddy-v1"`),
where `key` is the 32-byte key from pairing.

```json
{"t":"auth","mac":"5307f8dbf6502f6902556d4bb5ecac10b1ed5666c5cd08dab8ace1d813ca2cda"}
```

Reply: `{"t":"auth_ok"}` or `{"t":"error","code":"unauthorized"}`. On
`unauthorized` the companion forgets its key and offers pairing.

### Pairing

1. Companion → `{"t":"pair_request","client":"DeskYolk Windows"}`.
2. Board shows a 6-digit code (100000–999999) on screen for 120 s and
   replies `{"t":"pair_code","digits":6,"expires_s":120}`. The code itself
   is never sent.
3. The person types the code into the companion. The companion picks
   `client_nonce` (32 random hex characters) and computes
   `key = HMAC-SHA256(key = code as decimal ASCII, msg = client_nonce)`.
4. Companion → `{"t":"pair_confirm","nonce":"<client_nonce>","mac":"<hex>"}`,
   where `mac` is computed as in `auth` with the new key and the board's
   `hello` nonce.
5. Board derives the same key, checks `mac`, stores the key and replies
   `{"t":"paired"}`. The session is now authenticated.

A wrong code gets `unauthorized`; after 3 wrong codes (counted across new
codes and reconnects) the board discards the code and refuses
`pair_request` with `try_later` for 30 s, doubling after each further
lockout up to 1 h. A successful pairing resets the count. Pairing again replaces the
stored key (one paired companion per board).

Test vectors (both implementations must pass them):

| Input | Output |
|---|---|
| key = bytes 0x00…0x1f, nonce `0123456789abcdef` | mac `5307f8dbf6502f6902556d4bb5ecac10b1ed5666c5cd08dab8ace1d813ca2cda` |
| code 123456, client_nonce `00112233445566778899aabbccddeeff` | key `77ada289ffb9318a53a087b097970a068fb60046d95de4ba1f9f51f80552e623` |

## Companion → board

### stats (1 Hz)

Temperatures in °C, loads in percent, memory in MB, fan speeds in RPM. A
missing or `null` temperature or fan speed means unknown (shown as "—"); a
fan speed of 0 is a stopped fan. RAM is physical memory, not the commit charge.

```json
{"t":"stats","cpu_load":12.5,"cpu_temp":54,"gpu_load":30,"gpu_temp":61,"gpu_name":"RTX 4070",
 "ram_used_mb":12000,"ram_total_mb":32768,"vram_used_mb":2048,"vram_total_mb":12288,
 "cpu_fan_rpm":1250,"gpu_fan_rpm":0}
```

### media (on change, and every 5 s while playing)

`position` and `duration` in seconds, missing = unknown. `volume` 0–100
(system volume). `art_id` identifies the album art sent as a binary frame;
0 = no art. An empty `title` means no media session: the board shows
"Nothing playing". Send the art frame before the `media` message that
names it.

```json
{"t":"media","title":"Song","artist":"Artist","app":"Spotify","playing":true,
 "position":63,"duration":215,"volume":40,"art_id":3141592653}
```

### apps (on connect and on change)

At most 6 entries; extra entries are dropped. `slot` is what the board
sends back in `app.launch`. `icon_id` identifies the icon binary frame;
send icon frames before the `apps` message.

```json
{"t":"apps","apps":[{"slot":0,"name":"Spotify","icon_id":17},{"slot":1,"name":"Discord","icon_id":18}]}
```

### config (on connect and when settings change)

Every group is optional; a group that is present replaces what the board
stores for it (an empty string clears a field). Stored in NVS.

```json
{"t":"config",
 "printers":[{"kind":"klipper","name":"Voron 2.4","url":"http://voron.local:7125","key":""},
             {"kind":"bambu","name":"P1S"}],
 "moonraker":{"url":"http://voron.local:7125","key":""},
 "display":{"brightness":200,"idle_dim_s":120}}
```

`printers` is the whole list, up to 6, in the board's order; slot N is the
Nth entry. `kind` is `klipper`, `bambu` or `octoprint` (shown as not
supported yet); `name` is up to 23 bytes; `url` and `key` are sent only for
Klipper printers. When `printers` is present the board ignores `moonraker`.
The companion still sends `moonraker` with the first Klipper printer (empty
strings when there is none) so boards before 0.4, which know only that
group, keep one Klipper printer working.

`brightness` 0–255, `idle_dim_s` 0 = never dim. Bambu Lab sign-in details
never reach the board: the companion talks to Bambu's cloud and sends only
the printer status (below).

### bambu (on connect and on change)

```json
{"t":"bambu","slot":1,"phase":"printing","file":"Cable clip v2","pct":42,"remain_min":73,
 "layer":57,"layers":210,"nozzle":219.94,"nozzle_target":220,"bed":64.97,
 "bed_target":65,"color":"#00AE42","error":"HMS 0700_8000_0002_0001",
 "token_expired":false}
```

`slot` is the Bambu printer's place in the `printers` list; the companion
sends one message per Bambu slot. A message without `slot` goes to the first
Bambu slot (pre-0.4 companions); one naming a slot that isn't Bambu is
ignored. `phase` is one of `not_set_up`, `offline`, `idle`, `preparing`, `printing`,
`paused`, `finished`, `failed`; a missing phase means `not_set_up` and an
unknown one `idle`. `color` is the active spool colour and is left out when
there is no spool. `token_expired` asks the user to sign in again in the
companion. When the session ends the board shows the printer as offline.

### env (on connect, every 10 min, and when the weather changes)

```json
{"t":"env","now":1797436800,"utc_offset_s":-18000,"h24":false,
 "wx":{"temp":7.4,"hi":9,"lo":-2.5,"kind":"rain","day":false,"place":"Springfield","age":120}}
```

`now` is unix time and `utc_offset_s` the PC's current offset from UTC (an
offset beyond ±18 h is treated as 0). `h24` follows the Windows time format and
defaults to `true`. The board keeps its clock from this, falling back to SNTP
when it has internet but no companion. `wx` is left out when no city is set;
`kind` is one of `clear`, `partly`, `cloudy`, `fog`, `drizzle`, `rain`, `snow`,
`storm` (unknown means `cloudy`), `day` defaults to `true`, and temperatures
are in the units picked in the companion. `age` is the seconds since the
companion last fetched the weather (0 if missing); the board hides weather more
than 2 h old, so a forecast that stopped refreshing expires. The companion gets the weather from
Open-Meteo by the city name; nothing else leaves the PC.

### pcctl (on connect, on change, and when settings change)

```json
{"t":"pcctl","mic":true,"muted":false,"out":"Speakers (Realtek Audio)",
 "mac":"0A:1B:2C:3D:4E:5F","home":["mic","output","lock"]}
```

`mic` is whether the default microphone is muted, or `null` when there is
none. `muted` and `out` are the default playback device's mute and name. `mac`
is the PC's network card for Wake-on-LAN; the board saves it and sends the
magic packet (UDP broadcast, port 9) itself, since the companion is asleep
then. A malformed `mac` is ignored. `home` names the three Home-page quick
actions from `mic`, `mute`, `output`, `lock`, `sleep`, `screenshot`; without
it the board shows `mic`, `output`, `lock`.

### ota_begin / ota_end

```json
{"t":"ota_begin","size":1271717,"sha256":"<64 hex>"}
{"t":"ota_end"}
```

Between the two the companion sends binary frames of kind `0x03`. The board
replies `{"t":"ota_progress","pct":42}` to `ota_begin` and to every chunk; the
companion sends the next chunk only after that reply (one chunk in flight).
After `ota_end` the board replies `{"t":"ota_done"}` and reboots about 0.5 s
later, or `{"t":"error","code":"bad_message"}` if a chunk is out of order or
the size or SHA-256 does not match (the old firmware keeps running). Updates
run over either transport. A session that drops mid-update aborts it. Over USB
the link survives the reboot; the board's fresh `hello` is the sign it is back.

## Board → companion

### cmd

```json
{"t":"cmd","cmd":"media.playpause"}
{"t":"cmd","cmd":"media.next"}
{"t":"cmd","cmd":"media.prev"}
{"t":"cmd","cmd":"media.volume","value":40}
{"t":"cmd","cmd":"media.open"}
{"t":"cmd","cmd":"app.launch","slot":2}
{"t":"cmd","cmd":"pc.mic_toggle"}
{"t":"cmd","cmd":"pc.mute_toggle"}
{"t":"cmd","cmd":"pc.output_next"}
{"t":"cmd","cmd":"pc.lock"}
{"t":"cmd","cmd":"pc.sleep"}
{"t":"cmd","cmd":"pc.screenshot"}
```

`media.open` opens Spotify, or the PC's default music app if Spotify isn't installed.
`pc.output_next` makes the next active playback device the default.
`pc.sleep` is only sent after the person confirms on the board.

The companion launches only the entry it configured for `slot`; it never
runs a command sent by the board.

### state (on connect and every 10 s)

```json
{"t":"state","fw":"0.1.0","rssi":-58,"uptime_s":3600,"heap":81234}
```

### error

```json
{"t":"error","code":"unauthorized"}
{"t":"error","code":"bad_message"}
{"t":"error","code":"busy"}
{"t":"error","code":"try_later"}
```

## Binary frames

| Offset | Size | Field |
|---|---|---|
| 0 | 1 | kind: `0x01` album art, `0x02` app icon, `0x03` OTA chunk |
| 1 | 4 | id, little-endian (`art_id`, `icon_id`, or OTA byte offset) |
| 5 | n | payload |

- Art: 96×96 RGB565 little-endian, 18432 bytes.
- Icon: 48×48 RGB565 little-endian, 4608 bytes. The board caches icons in
  LittleFS by `icon_id`.
- OTA chunk: up to 4096 bytes of firmware image at the given offset; chunks
  arrive in order.

Frames with another kind or shorter than 5 bytes are dropped.

### Binary frames over USB

Over serial each binary frame is split into chunks of at most 2048 bytes and
sent as base64 (standard alphabet, with padding) in JSON lines, with the
fields in exactly this order:

```json
{"t":"bin","off":0,"len":18437,"d":"AQID..."}
```

`off` is the chunk's byte offset in the frame and `len` the whole frame's
length. The board answers each chunk with

```json
{"t":"bin_ok","off":2048}
```

(`off` = bytes received so far) and the companion sends the next chunk only
after that, so the board's 4 KB receive buffer cannot overflow. With no answer
in 2 s the companion sends the same chunk again (up to three times); the board
acks a repeat of its last chunk without storing it twice. A chunk out of order
or past `len` gets `{"t":"error","code":"bad_message"}` and drops the partial
frame. When the frame is complete the board acks the last chunk and then
handles the frame as if it had arrived over Wi-Fi.
