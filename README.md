![Status: Under Active Development](https://img.shields.io/badge/status-under%20active%20development-orange)


# Industrial LoRaWAN Class C Node — RS485 Energy Meter + 8× Relay + FRAM

**[🇸🇰 Slovenská verzia dokumentácie (README_SK.md)](README_SK.md)**

![Development Prototype — RAK7248 Gateway & Waveshare RP2040-LoRa Node](images/dev-prototype.jpg)

An industrial-grade, open-source **LoRaWAN Class C** telemetry and control node built on the **Waveshare RP2040-LoRa (SX1262)** module and a **32 KB I²C FRAM (MB85RC256V)** non-volatile memory. Designed for DIN-rail installation inside electrical distribution cabinets, it reads active energy (`kWh`) and power factor (`cos φ`) over **RS485 Modbus RTU** and provides real-time remote control of **8 relay channels**.

> [!WARNING]
> Replace `MASTER_AES_KEY` with your own (`openssl rand -hex 16`) before use. The key in this repository is public, so anyone can compute the keys of devices built with it.
>
> With `TEST_RELAYS_ON_BOOT` defined (default), every cold start switches all 8 relays one by one. Comment it out when real loads are connected. Mains wiring must be done by a qualified person.

## Key Features

* **True LoRaWAN Class C & RadioLib Callbacks:** Downlinks are executed as soon as they are received with native `RadioLib` persistence (`DevNonce`) and session state restoration across power outages.
* **Circular FRAM Storage (`MB85RC256V`):**
  * **Slot `#63` (Dedicated):** Stores LoRaWAN persistence (`DevNonce` / join parameters).
  * **Slots `#0–#62` (63-slot Ring Buffer):** Stores active session, monotonic sequence counter (`seq`), relay bitmask, and round parity bit (`PARNE`/`NEPARNE`) with CRC16 verification and hardware Write-Protect (`WP` on `GP22`).
  * **I²C Bus Recovery:** 9-clock SCL recovery routine before `Wire.begin()` prevents bus lockups after brownouts.
* **Dual Hardware Edition Auto-Detection (`GP26`):**
  * **Standard Edition (`GP26 = HIGH`):** Drives 8 non-latching relays or status LEDs directly via `ULN2803A` (`GP2, GP3, GP6–GP11`).
  * **Industry Edition (`GP26 = LOW` via `6.8 kΩ` pull-down):** Drives 8 **bistable (latching) 3 V relays** (e.g., *Omron G6KU-2F-Y 3VDC*) via `SPI0` + `2× 74HC595` shift registers + `4× TC1508S` dual H-bridges with sequential 20 ms pulsing (`~35 mA` peak) and zero holding current.
* **Replay Protection & Safe Command Handling:** Every Class C downlink is saved to FRAM (session counters + relay mask) *before* the relays are switched, so a downlink cannot be replayed after a reboot. After each restored session `FCntUp` is advanced by a reserve of 3 to cover a reset during RX1/RX2.
* **Zero-Touch Cryptographic Provisioning (`FIPS-197 AES-128`):** Derives unique `DevEUI`, `DevAddr`, `NwkSKey`, `AppSKey`, and `AppKey` from the RP2040's silicon 64-bit unique ID (`ID64`). Keys are never printed automatically—only on explicit request (`FFRST` button at boot, or `KEYS` in debug mode). Custom keys can be stored in FRAM instead.
* **Supply Rail Diagnostics & Airtime Protection:** Monitors `5 V` (`VSYS`) via `GP27`, protects relays during undervoltage (relays are released below `4.10 V` and switched on again only at `VSYS ≥ 4.58 V`; a relay command received during undervoltage is stored and executed after recovery, flag `relays_pending`), reports degraded operation on `FPort 10`, and suppresses immediate boot uplinks after Watchdog resets (`!watchdog_enable_caused_reboot()`).

## Electrical Safety & Isolation Notice

> **WARNING — HAZARDOUS VOLTAGES & GALVANIC ISOLATION:**
> 1. **SELV / PELV Power Supply:** Power the node exclusively from a certified DIN-rail **5 V DC SELV/PELV** power supply (e.g., *Mean Well HDR-15-5* or *HDR-30-5*) with short-circuit and overvoltage protection.
> 2. **Galvanically Isolated RS485 Transceiver:** Always use an isolated RS485 transceiver (e.g., *ISO3082*, *ADM2483*, or *MAX14850*) between the RP2040 UART0 (`GP0`/`GP1`) and the energy meter's `A`/`B` terminals to prevent ground loops and protect the MCU against mains transients.
> 3. **Relay Contact Clearance:** Maintain a minimum **6 mm creepage/clearance** between low-voltage logic traces (`3.3 V / 5 V`) and `230 V AC` relay output terminals on the PCB.

## Hardware Pinout (`Waveshare RP2040-LoRa`)

| Function | RP2040 GPIO | Direction | Hardware Connection / Notes |
| :--- | :---: | :---: | :--- |
| **SX1262 NSS / DIO1 / BUSY** | `GP13` / `GP16` / `GP18` | In/Out | Internal `SPI1` LoRa radio control |
| **SX1262 NRST / ANT_SW** | `GP23` / `GP17` | Output | Internal radio reset & RF switch |
| **SX1262 SCK / MOSI / MISO** | `GP14` / `GP15` / `GP24` | SPI1 | Internal `SPI1` bus |
| **RS485 UART0 TX / RX** | `GP0` / `GP1` | UART0 | Auto-direction isolated RS485 transceiver |
| **FRAM I²C0 SDA / SCL** | `GP4` / `GP5` | I2C0 | `MB85RC256V` (`0x50`, 400 kHz, `10 kΩ` pull-ups) |
| **FRAM Write-Protect (`WP`)** | `GP22` | Output | External `10 kΩ` pull-up to `3V3` (`HIGH` = locked) |
| **Standard Relays 1–8** | `GP2, 3, 6, 7, 8, 9, 10, 11` | Output | `ULN2803A` Darlington sink driver (`Standard Edition`) |
| **Industry SPI0 (`74HC595`)** | `GP2` (SCK), `GP3` (MOSI) | SPI0 | Shift register clock & data (`Industry Edition`) |
| **Industry Latch / `/OE`** | `GP6` (RCLK), `GP7` (`/OE`) | Output | `GP7` has external `10 kΩ` pull-up (`HIGH` = Hi-Z) |
| **DIP Switch 1–3 (Coax Loss)** | `GP12`, `GP19`, `GP20` | Input | External `10 kΩ` pull-ups (`LOW` = ON, TX power `14 + 0–7 dBm`) |
| **DIP Switch 4 (Activation)** | `GP21` | Input | `HIGH` (OFF) = **ABP**, `LOW` (ON) = **OTAA** |
| **Hardware Edition Detect** | `GP26` | Input | Floating/`HIGH` = **Standard**, `LOW` (`6.8 kΩ` PD) = **Industry** |
| **5 V Supply Monitor (`VSYS`)** | `GP27` (ADC1) | Analog | `10 kΩ / 10 kΩ` voltage divider from `5 V` rail |
| **Factory Reset (`FFRST`)** | `GP28` | Input | Tactile switch to `GND` + `10 kΩ` pull-up to `3V3` |
| **Service LED** | `GP25` | Output | On-board LED of the module |

### DIP switches

DIP switches are read **only at startup**. Restart the node after changing them. Each switch pulls its pin to GND, with an external 10 kΩ pull-up to 3V3.

- SW1, SW2, SW3: coax loss compensation +1, +2, +4 dB (0–7 dB)
- SW4: OFF = ABP, ON = OTAA

TX power is `14 + compensation` dBm (14–21 dBm). This assumes an antenna of up to about 2 dBi. With a higher gain antenna, reduce the setting to stay within the EU868 limits.

| SW1 (+1 dB) | SW2 (+2 dB) | SW3 (+4 dB) | Compensation | TX power |
|:---:|:---:|:---:|:---:|:---:|
| OFF | OFF | OFF | 0 dB | 14 dBm |
| ON | OFF | OFF | 1 dB | 15 dBm |
| OFF | ON | OFF | 2 dB | 16 dBm |
| ON | ON | OFF | 3 dB | 17 dBm |
| OFF | OFF | ON | 4 dB | 18 dBm |
| ON | OFF | ON | 5 dB | 19 dBm |
| OFF | ON | ON | 6 dB | 20 dBm |
| ON | ON | ON | 7 dB | 21 dBm |

### Service LED

The on-board LED of the module (`GP25`) is used in both editions. It does not switch any relay.

## LoRaWAN Protocol Specification (`EU868`, Class C)

### Uplink Ports (`Node -> Network Server`)

| `FPort` | Payload Size | Format & Byte Layout | Description |
| :---: | :---: | :--- | :--- |
| **`1`** | `4 Bytes` | `Float32 BE` (`total_kwh`) | **Normal Telemetry:** Healthy meter reading (minimum airtime) |
| **`3`** | `2 Bytes` | `[ErrorCode, SubCode]` | **Diagnostic Fault Report:** Meter faults on each failed reading; FRAM, supply and `cos φ` max. once per 24 h |
| **`4`** | `9 Bytes` | `[Vsys_dV, Flags, RelayMask, SlotInfo, Coax_dB, LastErr, CosPhi_pct, Pwr_Hi, Pwr_Lo]` | **Extended Node & Load Status:** Reply to `D001` or relay confirmation |
| **`11`** | `9 Bytes` | `3× int24 BE` (`lat, lon, alt`) | **GPS Position:** after start, once per 24 h, on `D002` or after a change |
| **`10`** | `4 Bytes` | `Float32 BE` (`total_kwh`) | **Degraded Telemetry:** Meter reading while node has active warning, `cos φ < 0.75` or debug mode is active |

### FPort 3: `[ErrorCode, SubCode]`

| Code | SubCode | Name | Meaning |
|---|---|---|---|
| `0x01` | `0xE2` | MODBUS_TIMEOUT | No answer: A/B wiring, baud rate or slave ID |
| `0x02` | `0xE0`, `0xE1`, `0xE3` | MODBUS_INVALID_FRAME | Wrong slave ID, function or CRC |
| `0x03` | `0x01`–`0x04` | MODBUS_EXCEPTION | Meter rejected the request |
| `0x04` | `0x00` | MODBUS_INVALID_VALUE | NaN, Inf or out of range (IEEE754 mode) |
| `0x10` | `0x00` | FRAM_I2C_ERROR | FRAM I2C communication failed |
| `0x11` | `0x00` | FRAM_VERIFY_ERROR | Read-back check failed |
| `0x20` | volts × 10 | POWER_UNDERVOLTAGE | 5 V rail below 4.50 V (once per outage; also sent when the rail does not recover within 60 s) |
| `0x21` | volts × 10 | POWER_OVERVOLTAGE | 5 V rail above 5.40 V |
| `0x30` | cos φ × 100 | LOW_POWER_FACTOR | cos φ below 0.75 with load above 50 W |

### FPort 4: node status

| Byte | JSON key | Meaning |
|---|---|---|
| 0 | `vsys_min_v` | Minimum VSYS, value / 10 |
| 1 | flags | bit 0 `fram_ok`, 1 `rs485_ok`, 2 `power_ok`, 3 `edition` (1 = Industry), 4 `activation` (1 = OTAA), 5 `cosphi_ok`, 6 `debug_mode`, 7 `relays_pending` (relay mask requested but relays not yet switched because of undervoltage) |
| 2 | `relay_mask` | Requested relay states, bit 0 = relay 1 (physically switched only when `relays_pending` = 0) |
| 3 | `fram_slot`, `fram_round` | bits 0–5 slot (0–62), bit 7 round |
| 4 | `coax_comp_db` | 0–7 dB |
| 5 | `last_error` | Last error code, 0 = none |
| 6 | `cos_phi` | value / 100 |
| 7–8 | `power_w` | uint16 BE, W |

### FPort 11: GPS position

Three signed 24-bit BE values: latitude (0.0001°), longitude (0.0001°), altitude (0.01 m).

### Downlinks (FPort 1)

| Action | HEX | Base64 | Codec JSON |
|---|---|---|---|
| Relay 1 ON / OFF | `A1A1` / `A100` | `oaE=` / `oQA=` | `{"relay":1,"state":1}` / `{"relay":1,"state":0}` |
| Relay 2 ON / OFF | `A2A2` / `A200` | `oqI=` / `ogA=` | `{"relay":2,"state":1}` / `{"relay":2,"state":0}` |
| Relay 3 ON / OFF | `A3A3` / `A300` | `o6M=` / `owA=` | `{"relay":3,"state":1}` / `{"relay":3,"state":0}` |
| Relay 4 ON / OFF | `A4A4` / `A400` | `pKQ=` / `pAA=` | `{"relay":4,"state":1}` / `{"relay":4,"state":0}` |
| Relay 5 ON / OFF | `A5A5` / `A500` | `paU=` / `pQA=` | `{"relay":5,"state":1}` / `{"relay":5,"state":0}` |
| Relay 6 ON / OFF | `A6A6` / `A600` | `pqY=` / `pgA=` | `{"relay":6,"state":1}` / `{"relay":6,"state":0}` |
| Relay 7 ON / OFF | `A7A7` / `A700` | `p6c=` / `pwA=` | `{"relay":7,"state":1}` / `{"relay":7,"state":0}` |
| Relay 8 ON / OFF | `A8A8` / `A800` | `qKg=` / `qAA=` | `{"relay":8,"state":1}` / `{"relay":8,"state":0}` |
| All ON / OFF | `AFFF` / `AF00` | `r/8=` / `rwA=` | `{"mask":255}` / `{"mask":0}` |
| Relay mask | `AF<XX>` | depends on mask | `{"mask":0..255}` |
| Request status | `D001` | `0AE=` | `{"diag":1}` |
| Request GPS | `D002` | `0AI=` | `{"gps":1}` |
| Set GPS | `D020` + lat (4 B) + lon (4 B) + alt (2 B) | depends on position | `{"set_gps":{"lat":48.148598,"lon":17.107748,"alt":150}}` |
| Debug on | `D011` | `0BE=` | `{"debug":1}` |
| Debug off | `D010` | `0BA=` | `{"debug":0}` |

`A101` (ON with value `01`) is accepted too, for all relays. In `D020`, lat and lon are int32 BE in millionths of a degree, alt is int16 BE in metres.

## FFRST button

**At power-up:** pressing the button prints the provisioning keys on USB serial. Holding it for more than 2 s also resets the session (session ring, slots `#0–#62`). The DevNonce (slot `#63`), custom keys and GPS are kept, so an OTAA node can join again without flushing the DevNonces in ChirpStack. After a reset of an ABP device, reactivate it in ChirpStack. To also wipe the DevNonce, compile with `#define FFRST_WIPE_DEVNONCE`; in that case flush the OTAA DevNonces in ChirpStack.

**While running:** hold for 10 s to toggle debug mode. The LED blinks 2× on entry and 3× on exit, and a status is sent on FPort 4. Debug mode has no timeout.

## USB serial commands (115200 baud, debug mode only)

| Command | Action |
|---|---|
| `DIAG` | Node, power, FRAM, RS485 and GPS diagnostics |
| `KEYS` | Keys as JSON for the QR label |
| `GPS <lat> <lon> <alt>` | Store position and send it, e.g. `GPS 48.148598 17.107748 150` |
| `ADDKEYS <deveui> <joineui> <appkey> <devaddr> <nwkskey> <appskey>` | Store custom keys (hex: 16, 16, 32, 8, 32, 32 characters), active after restart |
| `CLEARCFG` | Delete custom keys and GPS |

## LNS setup (ChirpStack v4)

- Region EU868, Class C enabled, OTAA or ABP to match SW4
- Copy the codec from `06_ChirpStack_Codec.js` into the device profile
- If your gateway filters DevAddr, allow `01000000-01FFFFFF` for ABP with derived keys. For OTAA with NetID `000000`, allow `00000000-01FFFFFF`.

## Project File Structure (Arduino IDE Multi-Tab)

```text
RP2040_LoRa_Meter_Node/
├── RP2040_LoRa_Meter_Node.ino   # Main configuration, Modbus settings & pinout
├── 01_Identity_Keys.h           # FIPS-197 AES-128 key derivation & QR JSON output
├── 02_Relays_IO.h               # Standard (ULN2803A) & Industry (74HC595) relay drivers
├── 03_FRAM_Storage.h            # Circular FRAM storage & RadioLib persistence callbacks
├── 04_Meter_Power.h             # VSYS supply filtering & RS485 Modbus RTU reader
├── 05_LoRa_Main.h               # LoRaWAN Class C state machine, setup() & loop()
└── 06_ChirpStack_Codec.js       # ChirpStack v4 JavaScript Uplink/Downlink codec
```

### Required Arduino Libraries
* **Board Core:** `Raspberry Pi Pico/RP2040` by Earle F. Philhower, III (`v4.x` / `v6.5.0+`)
* **LoRaWAN Stack:** `RadioLib` (`v8.0.0+`)
* **Modbus RTU:** `ModbusMaster` by Doc Walker

### Meter reading modes

Settings are at the top of `RP2040_LoRa_Meter_Node.ino`. Enable exactly one reading mode:

| Define | Use |
|---|---|
| `CITANIE_SIMULACIA` | No meter, sends 77.77 kWh |
| `CITANIE_IEEE754` | Float32 input registers (e.g. Eastron SDM) |
| `CITANIE_VZOREC` | Raw integer registers with a formula (FIRN LE-03M MID) |

Check the Modbus register addresses against your meter's manual.

## Example decoded uplink

```json
{
  "total_kwh": 77.77,
  "degraded": false
}
```
