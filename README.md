# esphome-tuya-lp

ESPHome external component for the **Tuya low-power MCU protocol**, used by battery
Wi-Fi sensors (door/window, PIR, temperature/humidity) where a small MCU watches the
sensor and only powers the ESP8266 module up to report an event.

ESPHome's built-in `tuya:` component speaks the regular (mains-powered) Tuya MCU
protocol and does not work with these devices: the command numbers overlap but
mean different things (`0x02` is the network status report, `0x08` is an MCU→module
event record), and the MCU will not send anything until the module reports
"connected to cloud".

## Usage

```yaml
external_components:
  - source: github://ficueu/esphome-tuya-lp
    components: [tuya_lp]

logger:
  hardware_uart: UART1        # UART0 belongs to the MCU, logs go out on GPIO2

uart:
  tx_pin: GPIO1
  rx_pin: GPIO3
  baud_rate: 9600

tuya_lp:
  ack_delay: 250ms            # optional, see below

binary_sensor:
  - platform: tuya_lp
    name: "Door"
    datapoint: 1
    device_class: door

sensor:
  - platform: tuya_lp
    name: "Battery level"     # raw value: enum 0/1/2 = low/medium/high
    datapoint: 3
```

A complete, tuned config is in [`example/door-sensor.yaml`](example/door-sensor.yaml).

### Configuration

| Option | Default | Description |
|---|---|---|
| `ack_delay` | `250ms` | Delay before an event record is acknowledged. The MCU cuts the module's power shortly after the last ack, so this gives the MQTT/API packet time to leave the radio. |

Platforms `binary_sensor` and `sensor` take `datapoint:` (DP id). `binary_sensor` publishes
`value != 0`; `sensor` publishes the numeric value (bool/enum/value/bitmap).

## Recommendations for battery devices

- **Use MQTT, not the native API.** With the API, Home Assistant has to notice the device
  and connect to it within the few seconds it is alive. With MQTT the device pushes its
  state as soon as it connects. Disable birth/will/shutdown messages so entities do not
  flip to `unavailable` every time the MCU cuts power.
- **Connect fast:** `fast_connect`, `bssid` + `channel`, static IP, broker by IP,
  `mdns: disabled`, no fallback AP / captive portal.
- `restore_from_flash: false` – nothing worth saving, and it avoids flash wear on every wake.

## How it works

1. Sends product query `0x01` (retried up to 5× at 1 s) and logs the MCU's product JSON.
2. Reports network status `0x02` from the real connection state:
   `0x02` no Wi-Fi → `0x03` Wi-Fi up → `0x04` once MQTT is connected
   (or an API client is connected, if MQTT is not used; or right away if neither is).
   Gating `0x04` on the transport means the MCU only starts dumping events when they
   can actually be delivered.
3. Parses `0x08` record reports (7-byte time header + DPs), dispatches DPs to the
   configured entities, then acks after `ack_delay`. `0x05` real-time reports (DPs only)
   are handled the same way per the spec, but have not been seen on real hardware yet.
4. On `0x03` / `0x04` from the MCU (Wi-Fi reset, usually a long press of the button) it
   acks and reports `0x01` (pairing) instead of ever reporting `0x04`. **Untested
   assumption:** the MCU keeps the module powered for its pairing window, which gives
   a window for OTA updates.

Unknown commands and DPs without an entity are logged.

Binary sensors get `trigger_on_initial_state: true` forced on: every wake is a fresh
boot, so the first event *is* the initial state, and with the ESPHome default the MQTT
entity would never publish it.

## Protocol notes (captured from product `bed2c50vohuzl24g`)

Frame: `55 AA <ver> <cmd> <len_hi> <len_lo> <data…> <sum>`, sum = all preceding bytes mod 256.

```
ESP> 55 AA 00 01 00 00 00                     product query
MCU> 55 AA 00 01 00 24 {"p":"bed2c50vohuzl24g","v":"1.0.0"} 39
ESP> 55 AA 00 02 00 01 02 04                  status: Wi-Fi not connected
MCU> 55 AA 00 02 00 00 01                     ack
ESP> 55 AA 00 02 00 01 03 05                  status: connected to router
ESP> 55 AA 00 02 00 01 04 06                  status: connected to cloud
MCU> 55 AA 00 08 00 0C 00 01 01 01 01 01 01 03 04 00 01 02 23
                      └ time hdr (flag 00 + junk) ┘ └ DP3 enum = 2 ┘
ESP> 55 AA 00 08 00 01 00 08                  ack OK
MCU> 55 AA 00 08 00 0C 00 02 02 02 02 02 02 01 01 00 01 00 22
                                               └ DP1 bool = 0 ┘
ESP> 55 AA 00 08 00 01 00 08
```

| DP | Type | Meaning |
|---|---|---|
| 1 | bool | contact: 0 closed, 1 open |
| 3 | enum | battery: 0 low, 1 medium, 2 high |

The MCU buffers state changes that happen while the module boots and sends them as
consecutive records, ~800 ms apart, each after the previous one was acked.
The garbage seen on the module's TX right after power-up is the ESP8266 ROM boot log
(74880 baud) and is ignored by the MCU.

## Testing without hardware

`tools/sim_mcu.py` plays the MCU on a pseudo-terminal and replays a capture
against a host build of the component:

```sh
esphome compile tools/sim-host.yaml
python3 tools/sim_mcu.py tools/.esphome/build/tuya-lp-sim/.pioenvs/tuya-lp-sim/program
```

It prints both sides of the conversation, the ack latency for each record, and the
resulting entity states, then sends a Wi-Fi reset to exercise maintenance mode.
