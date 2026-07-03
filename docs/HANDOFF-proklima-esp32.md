# Handoff: ProKlima portable AC → ESPHome / Home Assistant / HomeKit

## Goal

Local (no cloud) control of a **ProKlima JHS-A016-09KR2/A** ("Zircon", Bauhaus, manufactured by Dongguan JHS Electrical Co., Ltd. — *not* Midea, despite earlier assumption) via an ESP32 tapped into the AC's internal serial link. Target chain: ESPHome → Home Assistant climate entity → HomeKit Bridge → Apple Home.

## STATUS 2026-07-03: ✅ WORKING — full control + state mirror live in Home Assistant

- Protocol decoded (IR-style pulse frames on wire 1, key events only — see "PROTOCOL DECODED" below)
- Custom ESPHome component `components/jhs_ac/` implements a self-syncing climate entity: mirrors the power board's state machine by sniffing all key frames (manual presses AND our own injected ones), controls by injecting key frames via a PN2222 open-drain stage on GPIO25
- Verified end-to-end: HA climate card → injected keys → AC responds, panel display follows, mirror re-syncs from sniff-back
- Escape hatch: HA service `esphome.proklima_ac_sync_state` resyncs the mirror if it ever drifts
- Remaining (optional): room-temperature source (nothing on the wires — panel has its own NTC; options: tap panel NTC via ADC, add DS18B20/BME280, or feed an HA sensor), wire 4 purpose still unknown (idles low, only contact noise ever seen), HomeKit Bridge setup in HA

## Hardware situation (as built)

The AC has two boards: a panel/display board (main MCU, SOIC package, marking not yet read — flux residue) and a power board (relays, PSU, compressor control). They are linked by a **4-wire harness**, which is our tap point. Wire markings (printed insulation patterns) and measured facts:

| Wire | Marking | Function | Measured |
|------|---------|----------|----------|
| 1 | dashes (– – –) | data line A (assumed TX or RX) | idles near 5 V |
| 2 | + | supply | **4.95 V** (regulated 5 V rail) |
| 3 | − | GND | — |
| 4 | dots (· · ·) | data line B (assumed the other direction) | idles near 5 V |

Assumption to verify: this is a UART link between panel MCU and power-board MCU (classic two-MCU appliance split, Midea/Tuya-style architecture).

### ESP32 wiring (soldered, tap is in parallel — original harness stays connected and functional)

- ~~Wire 2 (+4.95 V) → ESP32 **VIN**~~ **ABANDONED 2026-07-03:** the AC's aux 5 V rail cannot power the ESP32 — connecting VIN causes the AC to show **E3** and the ESP to boot-loop (brown-out), even with `output_power: 8.5dB` + light power save. Wire 2 is disconnected and insulated; the ESP runs from a **separate USB phone charger** permanently.
- Wire 3 (GND) → ESP32 **GND** (common ground, shared rail)
- **470–1000 µF electrolytic** across VIN/GND close to the ESP (buffers WiFi TX current spikes on the AC's small aux supply)
- Wire 1 → **10 kΩ series** → **GPIO16**, with **15 kΩ pull-down** GPIO16→GND (divider: 5 V → ~3.0 V)
- Wire 4 → **10 kΩ series** → **GPIO17**, with **15 kΩ pull-down** GPIO17→GND

Board: **classic ESP32** dev board (not S2). 3 hardware UARTs available, GPIO matrix maps them freely.

### Hard constraints

- ESP32 GPIOs are **not 5 V tolerant** — dividers are mandatory on anything read from the bus.
- **Never USB and VIN simultaneously** — first flash via USB on the bench with the harness/VIN disconnected; afterwards OTA only.
- This wiring is **listen-only by design** (series 10k prevents driving the bus). Injection later requires an added open-drain transistor stage on a separate GPIO — do not attempt injection with current wiring.
- The stock firmware must keep handling all protection logic (compressor min-off timer ~3 min, evaporator frost protection, condensate tank-full interlock). We are eavesdropping, not replacing, until the protocol is fully understood.
- Watch for brown-outs of the AC's own panel (display flicker, phantom beeps) during WiFi/OTA — if the shared 5 V rail sags, fall back to a separate USB PSU for the ESP. Consider `wifi: output_power: 8.5dB` to reduce TX peaks.

## PROTOCOL DECODED (2026-07-03)

Wire 1 (dashes, GPIO16) carries an **IR-remote-style pulse-distance signal, not UART**:

- ~4.5 ms low leader + ~2.3 ms high, then 24 data bits + 2-bit `01` trailer
- Bit coding: mark ~237 µs; space ~263 µs = `0`, space ~763 µs = `1` (MSB first)
- Line idles high (~5 V), pulses low; decode with ESPHome `remote_receiver` (`inverted: true`), dump `pronto`
- Frame: `[0x30 addr] [key code] [checksum = 0x8A + key] [01]`
- Key codes: `00`=heartbeat (~9.5 s) `01`=mode `02`=temp− `03`=power `04`=timer `05`=fan `07`=sleep `08`=temp+
- Panel sends **key events only** — the power board owns the state machine. Injection = sending key frames (remote-control semantics, toggle/cycle only, no absolute setpoints).
- Wire 4 (dots, GPIO17): **no activity observed yet** in any mode (UART or pulse receiver) — either not a data line, or tap hardware fault (verify: harness side ~5 V idle, GPIO17 side ~3 V).

## Next steps (in order)

### 1. First flash (bench, USB)

Minimal ESPHome config with WiFi + OTA + API, verify it boots and is reachable. Then install in the AC, power from VIN, everything further via OTA.

### 2. Dual-UART sniffer

Two RX-only UART instances with hex debug logging:

```yaml
uart:
  - id: bus_a
    rx_pin: GPIO16
    baud_rate: 9600
    debug:
      direction: RX
      dummy_receiver: true
      sequence:
        - lambda: UARTDebug::log_hex(direction, bytes, ' ');
  - id: bus_b
    rx_pin: GPIO17
    baud_rate: 9600
    debug:
      direction: RX
      dummy_receiver: true
      sequence:
        - lambda: UARTDebug::log_hex(direction, bytes, ' ');
```

Start at **9600 8N1**; if output is garbage, iterate 4800 → 2400 → 19200 → 38400 (and try parity 8E1 if framing errors persist). Watch logs while pressing panel buttons and while the unit idles (expect periodic polling frames).

### 3. Protocol analysis

- Determine which wire is panel→power vs power→panel (button presses should originate on exactly one line).
- Look for frame structure: start byte, length, payload, checksum. Compare against known families:
  - **Midea UART protocol** (start byte `0xAA`, checksum = negative sum) — ESPHome `midea` component could then be used nearly as-is.
  - **Tuya MCU protocol** (header `0x55 0xAA`) — ESPHome `tuya` component applies.
  - Otherwise: custom JHS protocol → decode manually (map bytes to power/mode/fan/setpoint/temp sensor by correlating with button presses and state changes).
- Capture a labeled corpus: for each frame, note what was pressed / what state changed. Idle polling frames reveal the status/telemetry format (likely includes the unit's own NTC temperature reading — a key prize).

### 4. Build the real integration

Depending on findings: native `midea`/`tuya` component, or a custom ESPHome external component implementing the decoded protocol (climate entity: off/cool/dehumidify/fan, fan speeds, target temp 16–31 °C presumably, plus current-temp sensor and tank-full binary sensor if present in telemetry).

Injection hardware: wire 1 idles high via a **weak pull-up (≥ ~2 kΩ; 1 kΩ to GND pulls it low — verified 2026-07-03)**, so open-drain injection is safe: GPIO25 → 1 kΩ → PN2222 base, emitter → GND, collector → wire 1 (at the existing tap joint). Transistor sinks < 3 mA worst case. Injected frames are sniffed back by our own receiver on GPIO16, keeping the state mirror self-consistent.

### 5. HA / HomeKit

Climate entity appears via the ESPHome integration; expose through **HomeKit Bridge** (climate domain) → shows as thermostat in Apple Home.

## Fallback plan (proven viable, keep in back pocket)

If the 4-wire protocol turns out unreadable: **IR injection at the AC's own receiver.** The panel board has a 3-wire plug-in IR receiver (VCC/GND/DATA, 5 V). Options: drive DATA open-drain directly (demodulated signal, no 38 kHz carrier), or tape an IR LED over the receiver window. ESPHome `climate_ir` — likely protocol `zhlt01` (ZH/LT-01 remote family used by JHS rebrands); verify with `remote_receiver` + `dump: all` against the original remote. SmartIR code **2281** (Broadlink format) also exists for this exact model as reference material.

## Board reference photos / open questions

- SOIC chip marking on panel board: unread (wipe flux residue) — would settle MCU vs display-driver question.
- Power board: not yet photographed/inspected.
- Panel board has labeled test pads: **+5V, GND, BUZZ, SCK** near the MCU (SCK may hint at a clocked display bus — relevant if panel turns out to be a dumb slave).
