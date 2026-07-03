# ESPHome for ProKlima / JHS portable air conditioners

Local, cloud-free smart control for the **ProKlima JHS-A016-09KR2/A** portable AC
(sold by Bauhaus, manufactured by Dongguan JHS Electrical Co., Ltd.) — and likely other JHS-built
units — via an ESP32 soldered into the AC's internal wiring. Ends up as a real
climate entity in Home Assistant, a standalone web UI, and/or an Apple Home
thermostat via Homebridge + MQTT. No cloud, no vendor app.

**Features**

- Full control: power, mode (cool / dehumidify / fan), fan speed, setpoint 16–31 °C
- Live state mirror: manual button presses on the AC's panel are tracked in real time
- Self-verifying command injection (the ESP hears its own "key presses" on the wire)
- Three integration paths: Home Assistant (ESPHome native API), built-in web UI, MQTT → Homebridge → HomeKit

## How it works

The AC has two boards: a panel/display board and a power board, linked by a
4-wire harness. The interesting wire carries an **IR-remote-style pulse-distance
signal** (not UART!): the panel transmits *key events* — literally "the user
pressed MODE" — and the power board owns the entire state machine (setpoint,
mode, protections, compressor timing).

### Frame format (panel → power board, "wire 1")

```
Leader: ~4.5 ms low + ~2.3 ms high
24 bits, MSB first, pulse-distance coded:
  mark ~237 µs, space ~263 µs = 0, space ~763 µs = 1
Trailer: ~237 µs mark, ~158 µs space, ~842 µs mark
Line idles high (5 V), pulses low.

Payload: [0x30] [key] [0x8A + key]   (address, key code, checksum)
```

| Key  | Button    |
|------|-----------|
| 0x00 | heartbeat (~every 9.5 s) |
| 0x01 | mode      |
| 0x02 | temp −    |
| 0x03 | power     |
| 0x04 | timer     |
| 0x05 | fan speed |
| 0x07 | sleep     |
| 0x08 | temp +    |

Because the panel only ever sends key events, the ESP mirrors the power board's
state machine by *listening to every key* — the user's presses and its own
injected ones — and stays in sync. A `sync_state` service exists as an escape
hatch for the rare drift (see below).

## Hardware

```
AC 4-wire harness          ESP32 (classic, dev board)
──────────────────         ──────────────────────────
wire 1 (dashes) ──┬── 10k ── GPIO16   (RX sniff, 15k pulldown GPIO16→GND)
                  └── PN2222 collector          (TX inject)
                        base ── 1k ── GPIO25
                        emitter ── GND
wire 2 (+5V)    ──  DO NOT USE (see warning)
wire 3 (GND)    ──  ESP GND
wire 4 (dots)   ── 10k ── GPIO17   (15k pulldown; purpose unknown, idles low)
```

- The 10 kΩ + 15 kΩ divider protects the non-5V-tolerant ESP32 pins and makes
  the tap listen-only (5 V → ~3 V).
- Wire 1 idles high via a weak pull-up (≥ ~2 kΩ measured), so a small NPN
  pulling it low injects frames exactly like the panel does.

> ⚠️ **Do not power the ESP32 from the AC's internal 5 V rail.** The aux supply
> has no headroom: the AC throws error **E3** and the ESP brown-out loops, even
> with reduced WiFi TX power. Use a separate USB power supply; only GND and the
> two data taps connect to the AC.

> ⚠️ Mains voltage lives inside this appliance. Unplug it before opening,
> know what you're doing, and proceed at your own risk.

## Software setup

1. Copy `secrets.yaml.example` → `secrets.yaml`, fill in your values.
2. First flash over USB (`esphome run proklima-ac.yaml`), then OTA forever after.
3. The custom component lives in `components/jhs_ac/` and is referenced by the
   included `proklima-ac.yaml`.

After installing in the AC, sync the mirror once to the panel's actual state
(from Home Assistant: *Developer Tools → Actions →
`esphome.proklima_ac_sync_state`*, or use `tools/sync_state.py`):

```yaml
power: true        # is the unit on?
mode_idx: 0        # 0 = cool, 1 = dehumidify, 2 = fan
fan_high: false
setpoint: 21
```

## Integration paths

### Home Assistant
Standard ESPHome integration — the climate entity appears automatically.
Expose it to Apple Home via HA's HomeKit Bridge if you run HA.

### Standalone web UI
`web_server:` is enabled — browse to `http://proklima-ac.local` for full
control with zero additional infrastructure.

### HomeKit without Home Assistant (MQTT + Homebridge)
The config publishes the climate entity over MQTT. On any always-on box
(a Raspberry Pi that already runs Klipper works fine):

1. `apt install mosquitto` and create a user (`mosquitto_passwd`).
2. Install [homebridge-mqttthing](https://github.com/arachnetech/homebridge-mqttthing).
3. Add the HeaterCooler accessory — see `homebridge/klimaanlage.example.json`.

The AC then shows up in Apple Home as a normal air-conditioner tile with
temperature dial, fan speed slider, and Siri support.

## Repo layout

```
proklima-ac.yaml               ESPHome device config
components/jhs_ac/             custom climate component (mirror + injection)
homebridge/                    example mqttthing accessory config
tools/sync_state.py            CLI mirror resync via the native API
docs/HANDOFF-proklima-esp32.md the full reverse-engineering journey & protocol notes
```

## Findings that may help other units

- Protocol decoded live with ESPHome's `remote_receiver` + `dump: pronto` —
  if your unit's panel↔power link looks like garbage at every UART baud rate,
  try treating it as a remote-control pulse train.
- The AC's IR remote almost certainly uses the same codes (the panel appears to
  merge the IR receiver's demodulated output onto the same wire) — so
  `climate_ir`-style control should work too if you'd rather not solder.
- Wire 4 (power → panel?) never transmitted anything in any test. Tank-full and
  room temperature are *not* available on the harness; the display's room temp
  comes from an NTC on the panel board itself.

## License

MIT
