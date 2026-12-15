# RadioSwiss — Changelog

Changes are grouped by release. **[Unreleased]** collects work on `develop`; it does not imply availability on the store or in a stable package. Before publishing, bump the version in `CMakeLists.txt` and `app-builder.json` and move the notes into the release section.

## [0.3.1] — 2026-12-15

### Settings

- Split Settings into focused pages: common settings stay in Settings, while APRS/VHF, LoRa-APRS and beacon settings open contextually with `A` from their pages.
- `Esc` from a contextual settings page returns to the page it was opened from.

### Fixes

- Apply the saved dark/light theme immediately on startup instead of leaving the initial screen on the default theme.
- Keep menu icons transparent and correctly colored, including their initial state.

## [0.3.0] — 2026-12-15

### New features

- **MQTT broker TLS certificate verification**: with `tls=yes` the broker certificate is now verified against the system CA store and the hostname it was reached with (fail-closed: a failed handshake means no connection and nothing is published). New `ca_file` option for private or self-signed CAs: a PEM file whose root certificates are trusted for the broker connection. Verified end-to-end on a CardputerZero against a local TLS broker (TLSv1.3, custom CA, CONNECT/CONNACK).

### Settings

- MQTT rows on the Settings page: TLS toggle, `ca_file` path, username and a write-only password field.

## [0.2.0] — 2026-12-14

### New features

- **Optional MQTT output**: RadioSwiss can forward APRS packets received over the air on VHF or LoRa to an MQTT broker. Each message contains the TNC2 line and JSON metadata (`origin`, `src`, `gated`; LoRa adds `rssi_dbm` and `snr_db`). Packets received from APRS-IS and local packets are not forwarded. QoS 0, publish-only: the broker cannot send commands to the app.
- **ADS-B emergency alerts**: shows a notification per aircraft when a squawk code 7500 (unlawful interference), 7600 (radio failure) or 7700 (general emergency), or a Mode S TC28 emergency state, is detected. The same emergency does not generate repeated notifications during a session.

### Robustness and performance

- **VHF receiver watchdog**: if `rtl_fm` or `direwolf` dies, RadioSwiss tries to restart them with bounded, increasing backoff. After the maximum number of attempts it shows an error status instead of retrying forever.
- **Session persistence**: the packet log and the heard stations list are saved as JSONL in `session.jsonl` in the app's work directory and restored on the next start. Corrupted lines are ignored; the file is rewritten atomically.
- **Lower idle CPU usage**: the UI loop waits for the next LVGL timer instead of busy-waiting; the menu avoids unnecessary redraws.

### MQTT configuration

The MQTT output is **disabled by default** and does not change the APRS-IS rules, gating or any TX function. To enable it, configure `/etc/radio-swiss.conf` (or the per-user copy `~/.config/radio-swiss/radio-swiss.conf`):

```ini
[mqtt]
enabled=yes
host=broker.example.net
port=1883
tls=no
topic=radioswiss/packets
username=
password=
```

The Settings page lets you enable/disable the output and change the broker (`host` or `host:port`) and topic. TLS and credentials are set in the config file; the password is stored in clear text, so protect access to the file. For TLS use `tls=yes` and the broker's TLS port, typically `8883`.

The client uses MQTT 3.1.1, QoS 0, without retain; it keeps the connection alive and retries with backoff if the broker is unavailable. Publishing is best effort: QoS 0 does not guarantee delivery. APRS.fi is not supported as an upload destination: the service offers query APIs, not a public endpoint for submitting packets.

## [Unreleased]

## [0.1.1]

- Polar map of the selected ADS-B aircraft: track, heading vector, other aircraft, route airports and local position. Keyboard navigation and zoom; details and back to the list.
- Improved status bar clock rendering.

## [0.1.0]

- First public release of RadioSwiss for CardputerZero. See the README and the GitHub release notes for features and usage instructions.
