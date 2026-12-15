<p align="center">
  <img src="store_icon.png" alt="RadioSwiss icon" width="96" />
</p>

<h1 align="center">RadioSwiss</h1>

<p align="center">A Swiss army knife for radio amateurs on the M5Stack CardputerZero: APRS VHF iGate,
LoRa-APRS digipeater and tracker, GPS SmartBeaconing, RTL-SDR and CC1101 spectrum scanners, ADS-B receiver
with country and route, LoRa decoder (Meshtastic, MeshCore, LoRaWAN).</p>

<p align="center"><strong><a href="CHANGELOG.md">See the changelog for new features and release notes</a></strong></p>

<p align="center">
  <img src="screenshot/menu.png" alt="Main menu" width="320" />
  <img src="screenshot/aprs.png" alt="APRS VHF" width="320" />
</p>
<p align="center">
  <img src="screenshot/beacon.png" alt="Beacon / tracker" width="320" />
  <img src="screenshot/scanner.png" alt="RTL-SDR scanner" width="320" />
</p>
<p align="center">
  <img src="screenshot/adsb.png" alt="ADS-B aircraft" width="320" />
  <img src="screenshot/mesh.png" alt="LoRa decoder" width="320" />
</p>
<p align="center">
  <img src="screenshot/adsb_map.png" alt="ADS-B map" width="320" />
</p>

## Modules

| Module | Hardware | What it does |
| --- | --- | --- |
| **APRS VHF** | RTL-SDR on USB | `rtl_fm` + a private `direwolf` (AFSK1200, 144.800 MHz by default); received packets are gated to APRS-IS following the [IGate rules](https://www.aprs-is.net/IGating.aspx) (receive-only `qAO`, no `TCPIP`/`NOGATE`/`RFONLY`, third-party unwrapping, 30 s dupe filter). The RTL-SDR cannot transmit, so the station is a receive-only iGate (`R&`). |
| **LoRa-APRS** | Cap LoRa-1262 | 433.775 MHz SF12 BW125 CR4/5 (EU), other presets available. Receive and gate to APRS-IS, optional **fill-in digipeater** (`WIDE1-1` or our call → `MYCALL*`, dupe filter) and position beacon. |
| **Beacon / tracker** | GNSS of the Cap LoRa-1262 (optional) | Position from the fixed coordinates or from the GPS (falls back to fixed without a fix). Beacons on APRS-IS and/or LoRa at a fixed interval or with **SmartBeaconing** (HamHUD: rate follows speed, corner pegging). Course, speed and altitude are added when moving. |
| **Stations / Map** | – | Heard list (VHF, LoRa, NET) with distance, bearing and locator; polar map around your position. |
| **Scanner** | RTL-SDR | Band sweeps with `rtl_power`: 2 m, 70 cm, PMR446, airband, marine, FM broadcast, ISM 433, SRD 868, 6 m, 23 cm. Live trace, peak hold, strongest signals. The APRS VHF receiver is paused while the scanner owns the dongle and resumes afterwards. |
| **Sub-GHz** | Cap CC1101 | RSSI sweep of 433 / 868 / 315 / 915 MHz and 70 cm, plus an **analyzer** of the frequencies used by remotes and sensors. Receive only. *Experimental: see below.* |
| **ADS-B** | RTL-SDR | Raw IQ from `rtl_sdr` at 1090 MHz / 2 MS/s, decoded in the app: DF17/18 (callsign, CPR position, altitude, velocity, emitter category, emergency status), DF11 and the DF4/5/20/21 surveillance replies (altitude, **squawk**, on ground; accepted only for aircraft already confirmed by a CRC-checked frame). Offline **country of registration** from the ICAO address block. Optional online data from [adsbdb.com](https://www.adsbdb.com) via `curl`: **registration, type, operator and route** (origin → destination, flagged when the aircraft is far from that route). Emergency squawks (7500/7600/7700) are shown in red. A **map** shows the selected aircraft with its trail, heading, the other aircraft and the airports of its route. The APRS VHF receiver is paused meanwhile; needs a 1090 MHz antenna. |
| **LoRa decoder** | Cap LoRa-1262 | Receive-only, with the decoder of the author's *LoRa Decoder* app. Presets: Meshtastic (EU868 LongFast/MediumFast/LongSlow, EU433, US), MeshCore (EU Narrow, EU Legacy, US), LoRaWAN 868.1 (SF7/SF12). Every frame is decoded: **Meshtastic** (AES-CTR on every preset channel with the default key plus yours; text, position, node info, telemetry, traceroute, routing, waypoint, neighbor info…), **MeshCore** (adverts with name and position, Public channel and your channels verified and decrypted, path of repeaters), **LoRaWAN** (MAC header, DevAddr/NetID, join EUIs, FCnt; payload stays encrypted), otherwise raw hex/ASCII. Views: packets (decoded fields + hex dump), Meshtastic messages, Meshtastic nodes. LoRa-APRS is paused meanwhile. |
| **Hardware** | – | What was detected: RTL-SDR, cap type and how it was recognised, 5 V rail, GPS, network, helper tools. `R` probes the cap again. |

The cap on the EXT header is detected at start: the antenna-switch expander of the Cap LoRa-1262
answers at `0x43` on `/dev/i2c-1`; otherwise the CC1101 `PARTNUM`/`VERSION` registers are read on
`/dev/spidev0.1`. Both caps use the same SPI chip select, so only one radio module is active at a
time. You can force the type with `[cap] type=` in the config.

**Nothing transmits** until you set a valid callsign, and every transmit function (LoRa beacon,
digipeater, VHF→LoRa bridge) is off by default. Transmitting needs an amateur radio licence.

## Keys

`Fn+H` (Help) shows the keys of the current page on the device too.

**Everywhere**

| Key | Action |
| --- | --- |
| `4` `5` `6` `7` `8` | Menu, APRS VHF, LoRa-APRS, Stations, Settings |
| Arrows: `Fn+F` `Fn+X` `Fn+Z` `Fn+C` (↑ ↓ ← →), or bare `F` `X` `Z` `C` | Move, select, change values |
| `Esc` | Back to the menu (or to the originating area from contextual settings); hold it on the menu to exit |
| `Fn+H` | Help: keys of the current page |
| `Fn+J` | Screenshot (saved to `~/Pictures/Screenshots`) |
| `T` | Light / dark theme (Menu, Settings) |

**Menu**

| Key | Action |
| --- | --- |
| Arrows | Move between the 10 module tiles |
| `Enter` | Open the module |

**APRS VHF** (`5`)

| Key | Action |
| --- | --- |
| `↑` `↓` / `Enter` | Select packet / packet detail |
| `G` | Filter: VHF + NET / VHF only / gated |
| `V` | VHF receiver on / off |
| `B` | Send the position beacon now |
| `A` | APRS settings |
| `E` | Clear the packet log |

**LoRa-APRS** (`6`)

| Key | Action |
| --- | --- |
| `↑` `↓` / `Enter` | Select packet / packet detail |
| `D` | Digipeater on / off (transmits) |
| `G` | LoRa → APRS-IS gate on / off |
| `B` | Send the position beacon now |
| `A` | LoRa settings |
| `E` | Clear the packet log |

**Stations** (`7`)

| Key | Action |
| --- | --- |
| `↑` `↓` / `Enter` | Select station / details |
| `S` | Sort by time / distance |
| `R` | RF only / all |
| `M` | Show the station on the map |
| `E` | Clear the list |

**Settings** (`8`)

Common app/RF output options: callsign and passcode, MQTT output and theme. Press `C` inside an area to edit its settings instead:

| Context | Options |
| --- | --- |
| `8` Settings | Station identity, MQTT output, theme |
| `5` APRS VHF | APRS-IS / iGate, VHF receiver settings |
| `6` LoRa-APRS | LoRa cap, channel, TX power, digipeating/bridging |
| Beacon | Position, GPS, SmartBeaconing, APRS symbol/comment |

| Key | Action |
| --- | --- |
| `↑` `↓` | Select row |
| `←` `→` | Change value |
| `Enter` | Edit text / toggle; `Enter` saves, `Esc` cancels the edit |

**Map**

| Key | Action |
| --- | --- |
| `←` `→` | Select station |
| `↑` `↓` | Zoom in / out |
| `A` | Automatic range |

Dots: VHF green, LoRa blue, APRS-IS grey; centre on the fixed or GPS position.

**Beacon**

| Key | Action |
| --- | --- |
| `B` | Send the position beacon now |
| `P` | Position: fixed / GPS |
| `S` | SmartBeaconing on / off |
| `N` | APRS-IS beacon interval |
| `L` | LoRa beacon interval (transmits) |
| `A` / `Enter` | Beacon settings |

**Scanner** (RTL-SDR) and **Sub-GHz** (Cap CC1101)

| Key | Action |
| --- | --- |
| `←` `→` | Band preset (Sub-GHz: also the analyzer) |
| `Enter` | Start / stop the sweep |
| `↑` `↓` | Select peak |
| `P` | Peak hold on / off |
| `Esc` | Stop and back to the menu (APRS VHF resumes) |

**ADS-B**

| Key | Action |
| --- | --- |
| `↑` `↓` | Select aircraft |
| `Enter` | Details: country, squawk, category, registration, type, operator, route; `↑` `↓` scroll |
| `M` | Map of the selected aircraft (from the list or the details) |
| `S` | Sort by distance / altitude / recent |
| `Esc` | Stop and back to the menu (APRS VHF resumes) |

On the map (`M`): `←` `→` next / previous aircraft, `↑` `↓` zoom, `A` automatic range, `Enter` details,
`Esc` or `M` back to the list. It shows the selected aircraft with its trail (last positions) and heading,
the other aircraft as grey dots, and the origin / destination airports of its route (hollow on the edge
when they are out of range). The map is centred on your fixed or GPS position, or on the aircraft when
you have none.

**LoRa Decoder**

| Key | Action |
| --- | --- |
| `←` `→` | Preset: Meshtastic, MeshCore, LoRaWAN |
| `N` | View: packets → Meshtastic messages → nodes |
| `↑` `↓` | Select packet / message / node |
| `Enter` | Decoded fields and hex dump; `↑` `↓` scroll |
| `E` | Clear |
| `Esc` | Stop, LoRa-APRS resumes |

**Hardware**

| Key | Action |
| --- | --- |
| `R` | Detect the cap again |
| `↑` `↓` | Scroll |

## Hardware

| Part | Notes |
| --- | --- |
| M5Stack CardputerZero | Debian 13 image with APPLaunch |
| RTL-SDR dongle (R820T/R828D) | USB-A port. The board has one USB controller: adb and the dongle are exclusive, use SSH while the dongle is plugged in |
| M5Stack Cap LoRa-1262 | NSS G7 (`spidev0.1`), RST G26, BUSY G22, DIO1 G23, antenna switch PI4IOE5V6408 P0 at `0x43`, GNSS ATGM336H on `/dev/serial0` 115200. Matched for 868–923 MHz: 433 MHz works with reduced range |
| M5Stack Cap CC1101 | CS G7 (`spidev0.1`), POWER_EN G26, NFC (ST25R3916) CS G22 held high, GDO0 G15, RF switch SW0 G14 |

The app switches on the 5 V rail of the EXT header (`/sys/class/leds/ext_5v_out/brightness`) and
restores it on exit. `direwolf` and `rtl-sdr` are installed as package dependencies.

### Cap CC1101: experimental

Detection, sweeps and the analyzer work on the real cap (noise floor about −95 dBm with the
narrow filter; `[cap] cc1101_settle_us` trades sweep speed for a steadier floor). The second RF
switch line (`SW1`) is not routed to a known GPIO, so the band filter selection may be incomplete
(`[cap] cc1101_pin_rf_sw1`).

## Configuration

`/etc/radio-swiss.conf` (packaged defaults) and `~/.config/radio-swiss/radio-swiss.conf`
(per-user copy, created on the first change from the Settings page). The app updates its own
sections in place and keeps your comments; `[radio]` (SX1262 wiring), `[cap]` (cap type, CC1101
wiring), `[tools]`, `[adsb]` (1090 MHz gain, online lookup on/off) and `[mesh]` (decoder preset, Meshtastic channel name and base64 PSK) are only read. The file is documented inline.

An optional **MQTT output** (`[mqtt]`, off by default) publishes the TNC2 line of every received RF packet (VHF and LoRa) as JSON (`origin`, `tnc2`, `src`, `gated`, `rssi_dbm`/`snr_db` for LoRa) to a topic, QoS 0, plain TCP or TLS (`tls=yes`, port 8883). It is publish-only and never affects gating or TX. The broker host, port, topic, TLS toggle, username and password are edited under common `Settings` (the password is write-only in the UI and stored in the user config, which is created `0600`).

With `tls=yes` the broker certificate is **verified** against the system CA store and the hostname is checked (fail-closed: a failed handshake means no connection and nothing is published, there is no plaintext fallback). For a private or self-signed CA, set `ca_file=/path/to/ca.pem` in `[mqtt]`; without it the handshake fails and the MQTT status shows the TLS error.

## Build

Everything builds inside a podman image `cardputerzero-dev` (Debian trixie with CMake, Ninja, SDL2,
FreeType, libpng/jpeg, fmt and the `aarch64-linux-gnu` cross toolchain):

```sh
alias czb='podman run --rm --userns=keep-id -v "$PWD":/src -w /src cardputerzero-dev'
czb cmake --preset linux-x86-64 && czb cmake --build --preset linux-x86-64-dbg   # SDL simulator
czb ctest --test-dir build/linux-x86-64 -C Debug --output-on-failure             # host tests
czb cmake --workflow --preset cp0-cross-package                                  # dist/RadioSwiss_<ver>_arm64.deb
```

The desktop build runs every radio on simulated backends (fictitious `…SIM` stations around
Florence, a moving GPS, synthetic spectra, circling aircraft with canned lookup data, Meshtastic / MeshCore / LoRaWAN traffic) and marks the page title with `*`.

Tests: `aprs` (AX.25/APRS decoding checked against aprslib vectors, IGate rules), `integrations`
(Mode S against published ADS-B vectors incl. DF4/DF20, ICAO country blocks, adsbdb answers, AES-128 FIPS-197,
Meshtastic frames generated with Python `cryptography`, decoder packet log), `loradec` (the LoRa Decoder
library tests: Meshtastic, MeshCore, LoRaWAN), `modules`
(NMEA, SmartBeaconing, digipeater, rtl_power parsing, CC1101 register math, hardware detection),
`services` (direwolf pipeline, fake APRS-IS server, LoRa worker, fake rtl_power, Sub-GHz scanner,
GPS over a pty, fake `rtl_sdr` IQ stream and a hung dongle, aircraft lookup with a fake server, Meshtastic over the LoRa worker), `config` (shipped config, in-place save).

## Other apps by the author

Also on the CardputerZero AppStore (type the share code in the store to jump to the app):

| App | Share code | What it does | Source |
| --- | --- | --- | --- |
| **IGate APRS** | `IGAT` | Portable APRS iGate: RTL-SDR + Direwolf on 144.800, LoRa-APRS, gated to APRS-IS | [CardputerZero-IGateAPRS](https://github.com/marcs7/CardputerZero-IGateAPRS) |
| **LoRa Decoder** | `LRDC` | Scan LoRa bands, decode Meshtastic, MeshCore and LoRaWAN packets (Cap LoRa-1262) | [CardputerZero-LoRa-Decoder](https://github.com/marcs7/CardputerZero-LoRa-Decoder) |

## Credits and license

RadioSwiss by **MarcS7 - IS0LTD** ([marcs7](https://github.com/marcs7)). The APRS engine comes from
the author's [IGate APRS](https://github.com/marcs7/CardputerZero-IGateAPRS) app, the LoRa packet
decoder from the author's [LoRa Decoder](https://github.com/marcs7/CardputerZero-LoRa-Decoder) app. ICAO
address blocks as tabulated by [tar1090](https://github.com/wiedehopf/tar1090); aircraft and route
data from [adsbdb](https://www.adsbdb.com).

GPL-3.0-or-later (`LICENSE`). Files kept from the M5Stack CardputerZero template stay MIT
(`LICENSES/MIT-M5Stack-Template.txt`). Fonts and sounds: see `assets/fonts/LICENSE.txt`.
