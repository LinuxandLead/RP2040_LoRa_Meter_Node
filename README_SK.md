![Status: Under Active Development](https://img.shields.io/badge/status-under%20active%20development-orange)


# Priemyselný LoRaWAN Class C uzol — RS485 elektromer + 8× relé + FRAM

**[🇬🇧 English documentation (README.md)](README.md)**

![Development Prototype — RAK7248 Gateway & Waveshare RP2040-LoRa Node](images/dev-prototype.jpg)


Priemyselný, plne otvorený **LoRaWAN Class C** telemetrický a riadiaci uzol postavený na module **Waveshare RP2040-LoRa (SX1262)** a energeticky nezávislej pamäti **32 KB I²C FRAM (MB85RC256V)**. Zariadenie je navrhnuté na montáž na DIN lištu do elektrických rozvádzačov — vyčítava činnú energiu (`kWh`) a účinník (`cos φ`) zo zbernice **RS485 Modbus RTU** a umožňuje okamžité diaľkové spínanie **8 reléových výstupov**.

> [!WARNING]
> Pred použitím nahraď `MASTER_AES_KEY` vlastným (`openssl rand -hex 16`). Kľúč v tomto repozitári je verejný, takže kľúče zariadení s ním postavených si vie dopočítať ktokoľvek.
>
> So zapnutým `TEST_RELAYS_ON_BOOT` (predvolene) sa pri každom studenom štarte postupne zopne všetkých 8 relé. Pri pripojenej záťaži ho zakomentuj. Zapojenie sieťového napätia smie robiť len kvalifikovaná osoba.

## Kľúčové vlastnosti

* **Skutočný LoRaWAN Class C a RadioLib callbacky:** Downlink príkazy sa vykonajú hneď po prijatí, s natívnou obnovou perzistencie (`DevNonce`) aj aktívnej relácie po výpadku napájania.
* **Cirkulačná FRAM pamäť (`MB85RC256V`):**
  * **Slot `#63` (vyhradený):** Ukladá LoRaWAN perzistenciu (`DevNonce` / join parametre).
  * **Sloty `#0–#62` (63-slotový kruhový buffer):** Ukladá aktívnu reláciu, monotónne rastúce poradové číslo (`seq`), bitovú masku 8 relé a bit párneho/nepárneho kola (`PARNE`/`NEPARNE`) s CRC16 ochranou a hardvérovým zámkom zápisu (`WP` na `GP22`).
  * **Obnova I²C zbernice (`Bus Recovery`):** 9-taktová SCL sekvencia pred `Wire.begin()` bezpečne uvoľní zbernicu po náhlom poklese napätia.
* **Automatická detekcia revízie PCB (`GP26`):**
  * **Standard Edition (`GP26 = HIGH`):** Spína 8 bežných relé alebo indikačných LED cez `ULN2803A` (`GP2, GP3, GP6–GP11`).
  * **Industry Edition (`GP26 = LOW` cez `6,8 kΩ` pull-down):** Spína 8 **bistabilných 3 V relé** (napr. *Omron G6KU-2F-Y 3VDC*) cez `SPI0` + `2× 74HC595` + `4× TC1508S` dvojitý H-mostík sekvenčnými 20 ms impulzmi (špičkový odber iba `~35 mA`, nulový prídržný prúd).
* **Ochrana proti replay a bezpečné spracovanie príkazov:** Každý Class C downlink sa pred spínaním relé uloží do FRAM (počítadlá relácie + maska relé), takže ho nemožno po reštarte zopakovať. Po každej obnovenej relácii sa `FCntUp` posunie o rezervu 3, aby sa pokryl reset počas RX1/RX2.
* **Kryptografický provisioning (`FIPS-197 AES-128`):** Jednosmerne odvodzuje jedinečné `DevEUI`, `DevAddr`, `NwkSKey`, `AppSKey` a `AppKey` z kremíkového 64-bitového ID čipu RP2040 (`ID64`). Kľúče sa nikdy nevypisujú automaticky — iba na vyžiadanie (tlačidlom `FFRST` pri štarte alebo príkazom `KEYS` v debug režime). Namiesto nich možno vo FRAM uložiť vlastné kľúče.
* **Diagnostika napájania a ochrana airtime:** Sleduje `5 V` vetvu (`VSYS`) cez `GP27`, chráni relé pri podpätí (pod `4,10 V` ich uvoľní a znova zopne až pri `VSYS ≥ 4,58 V`; príkaz na relé prijatý pri podpätí sa uloží a vykoná po zotavení, príznak `relays_pending`), hlási degradovaný stav na `FPort 10` a po Watchdog resete nevysiela okamžite (`!watchdog_enable_caused_reboot()`), čím chráni EU868 Duty Cycle.

## Elektrická bezpečnosť a galvanické oddelenie

> **UPOZORNENIE — NEBEZPEČNÉ NAPÄTIE A GALVANICKÁ IZOLÁCIA:**
> 1. **Zdroj SELV / PELV:** Uzol napájajte výhradne z certifikovaného priemyselného **5 V DC SELV/PELV** zdroja na DIN lištu (napr. *Mean Well HDR-15-5* alebo *HDR-30-5*) s ochranou proti skratu a prepätiu.
> 2. **Galvanicky oddelený prevodník RS485:** Medzi UART0 procesora RP2040 (`GP0`/`GP1`) a svorky `A`/`B` elektromera vždy použite izolovaný RS485 transceiver (napr. *ISO3082*, *ADM2483* alebo *MAX14850*) na zabránenie zemným slučkám a ochranu MCU pred prepätím zo siete.
> 3. **Izolačné vzdialenosti na PCB:** Medzi nízkonapäťovými cestami (`3,3 V / 5 V`) a silovými svorkami relé (`230 V AC`) dodržte vzdušnú aj povrchovú vzdialenosť minimálne **6 mm**.

## Pinová mapa (`Waveshare RP2040-LoRa`)

| Funkcia | RP2040 GPIO | Smer | Hardvérové zapojenie / Poznámka |
| :--- | :---: | :---: | :--- |
| **SX1262 NSS / DIO1 / BUSY** | `GP13` / `GP16` / `GP18` | In/Out | Interné riadenie rádia SX1262 na `SPI1` |
| **SX1262 NRST / ANT_SW** | `GP23` / `GP17` | Výstup | Interný reset rádia a RF prepínač antény |
| **SX1262 SCK / MOSI / MISO** | `GP14` / `GP15` / `GP24` | SPI1 | Interná zbernica `SPI1` |
| **RS485 UART0 TX / RX** | `GP0` / `GP1` | UART0 | Izolovaný RS485 prevodník s auto-direction |
| **FRAM I²C0 SDA / SCL** | `GP4` / `GP5` | I2C0 | `MB85RC256V` (`0x50`, 400 kHz, `10 kΩ` pull-upy) |
| **FRAM Write-Protect (`WP`)** | `GP22` | Výstup | Externý `10 kΩ` pull-up na `3V3` (`HIGH` = zamknuté) |
| **Standard Relé 1–8** | `GP2, 3, 6, 7, 8, 9, 10, 11` | Výstup | Budič `ULN2803A` (`Standard Edition`) |
| **Industry SPI0 (`74HC595`)** | `GP2` (SCK), `GP3` (MOSI) | SPI0 | Posuvné registre `74HC595` (`Industry Edition`) |
| **Industry Latch / `/OE`** | `GP6` (RCLK), `GP7` (`/OE`) | Výstup | `GP7` má externý `10 kΩ` pull-up (`HIGH` = Hi-Z) |
| **DIP prepínač 1–3 (Útlm koaxu)** | `GP12`, `GP19`, `GP20` | Vstup | Externé `10 kΩ` pull-upy (`LOW` = ZAP, výkon `14 + 0–7 dBm`) |
| **DIP prepínač 4 (Aktivácia)** | `GP21` | Vstup | `HIGH` (OFF) = **ABP**, `LOW` (ON) = **OTAA** |
| **Detekcia revízie dosky** | `GP26` | Vstup | Voľný/`HIGH` = **Standard**, `LOW` (`6,8 kΩ` PD) = **Industry** |
| **Meranie 5 V napájania (`VSYS`)** | `GP27` (ADC1) | Analóg | Odporový delič `10 kΩ / 10 kΩ` z `5 V` vetvy |
| **Factory Reset (`FFRST`)** | `GP28` | Vstup | Tlačidlo proti `GND` + `10 kΩ` pull-up na `3V3` |
| **Servisná LED** | `GP25` | Výstup | LED priamo na module |

### DIP prepínače

Prepínače sa načítavajú **iba pri štarte**. Po zmene polohy uzol reštartuj. Každý prepínač spína svoj pin proti GND, pin má externý 10 kΩ pull-up na 3V3.

- SW1, SW2, SW3: kompenzácia útlmu koaxu +1, +2, +4 dB (0–7 dB)
- SW4: OFF = ABP, ON = OTAA

Výstupný výkon je `14 + kompenzácia` dBm (14–21 dBm). Predpokladá sa anténa do cca 2 dBi. Pri väčšom zisku nastavenie zníž, aby si dodržal limity EU868.

| SW1 (+1 dB) | SW2 (+2 dB) | SW3 (+4 dB) | Kompenzácia | Výkon TX |
|:---:|:---:|:---:|:---:|:---:|
| OFF | OFF | OFF | 0 dB | 14 dBm |
| ON | OFF | OFF | 1 dB | 15 dBm |
| OFF | ON | OFF | 2 dB | 16 dBm |
| ON | ON | OFF | 3 dB | 17 dBm |
| OFF | OFF | ON | 4 dB | 18 dBm |
| ON | OFF | ON | 5 dB | 19 dBm |
| OFF | ON | ON | 6 dB | 20 dBm |
| ON | ON | ON | 7 dB | 21 dBm |

### Servisná LED

V oboch verziách sa používa LED priamo na module (`GP25`). Neprepína žiadne relé.

## Špecifikácia LoRaWAN protokolu (`EU868`, Class C)

### Uplink porty (`Uzol -> Sieťový server`)

| `FPort` | Dĺžka dát | Formát a rozloženie bajtov | Popis |
| :---: | :---: | :--- | :--- |
| **`1`** | `4 bajty` | `Float32 BE` (`total_kwh`) | **Bežná telemetria:** Zdravý odpočet energie (minimálny airtime) |
| **`3`** | `2 bajty` | `[ErrorCode, SubCode]` | **Diagnostika poruchy:** Chyba elektromera pri každom neúspešnom odpočte; FRAM, napájanie a `cos φ` max. 1× za 24 h |
| **`4`** | `9 bajtov` | `[Vsys_dV, Flags, RelayMask, SlotInfo, Coax_dB, LastErr, CosPhi_pct, Pwr_Hi, Pwr_Lo]` | **Rozšírený status uzla a odberu:** Odpoveď na `D001` alebo potvrdenie relé |
| **`11`** | `9 bajtov` | `3× int24 BE` (`lat, lon, alt`) | **GPS poloha:** po štarte, raz za 24 h, na `D002` alebo po zmene |
| **`10`** | `4 bajty` | `Float32 BE` (`total_kwh`) | **Degradovaná telemetria:** Odpočet počas aktívneho varovania uzla, pri `cos φ < 0,75` alebo pri aktívnom debug režime |

### FPort 3: `[ErrorCode, SubCode]`

| Kód | SubCode | Názov | Význam |
|---|---|---|---|
| `0x01` | `0xE2` | MODBUS_TIMEOUT | Bez odpovede: vodiče A/B, baudrate alebo Slave ID |
| `0x02` | `0xE0`, `0xE1`, `0xE3` | MODBUS_INVALID_FRAME | Zlé Slave ID, funkcia alebo CRC |
| `0x03` | `0x01`–`0x04` | MODBUS_EXCEPTION | Elektromer dotaz odmietol |
| `0x04` | `0x00` | MODBUS_INVALID_VALUE | NaN, Inf alebo hodnota mimo rozsahu (režim IEEE754) |
| `0x10` | `0x00` | FRAM_I2C_ERROR | Zlyhala I2C komunikácia s FRAM |
| `0x11` | `0x00` | FRAM_VERIFY_ERROR | Zlyhalo spätné overenie zápisu |
| `0x20` | napätie × 10 | POWER_UNDERVOLTAGE | 5 V vetva pod 4,50 V (raz za výpadok; posiela sa aj vtedy, ak sa vetva nezotaví do 60 s) |
| `0x21` | napätie × 10 | POWER_OVERVOLTAGE | 5 V vetva nad 5,40 V |
| `0x30` | cos φ × 100 | LOW_POWER_FACTOR | cos φ pod 0,75 pri odbere nad 50 W |

### FPort 4: status uzla

| Bajt | JSON kľúč | Význam |
|---|---|---|
| 0 | `vsys_min_v` | Minimálne VSYS, hodnota / 10 |
| 1 | príznaky | bit 0 `fram_ok`, 1 `rs485_ok`, 2 `power_ok`, 3 `edition` (1 = Industry), 4 `activation` (1 = OTAA), 5 `cosphi_ok`, 6 `debug_mode`, 7 `relays_pending` (maska relé je požadovaná, ale relé ešte nie sú zopnuté kvôli podpätiu) |
| 2 | `relay_mask` | Požadovaný stav relé, bit 0 = relé 1 (fyzicky zopnuté až keď `relays_pending` = 0) |
| 3 | `fram_slot`, `fram_round` | bity 0–5 slot (0–62), bit 7 kolo |
| 4 | `coax_comp_db` | 0–7 dB |
| 5 | `last_error` | Posledný kód chyby, 0 = bez chyby |
| 6 | `cos_phi` | hodnota / 100 |
| 7–8 | `power_w` | uint16 BE, W |

### FPort 11: GPS poloha

Tri signed 24-bit BE hodnoty: zemepisná šírka (0,0001°), dĺžka (0,0001°), nadmorská výška (0,01 m).

### Downlinky (FPort 1)

| Akcia | HEX | Base64 | JSON pre kodek |
|---|---|---|---|
| Relé 1 ZAP / VYP | `A1A1` / `A100` | `oaE=` / `oQA=` | `{"relay":1,"state":1}` / `{"relay":1,"state":0}` |
| Relé 2 ZAP / VYP | `A2A2` / `A200` | `oqI=` / `ogA=` | `{"relay":2,"state":1}` / `{"relay":2,"state":0}` |
| Relé 3 ZAP / VYP | `A3A3` / `A300` | `o6M=` / `owA=` | `{"relay":3,"state":1}` / `{"relay":3,"state":0}` |
| Relé 4 ZAP / VYP | `A4A4` / `A400` | `pKQ=` / `pAA=` | `{"relay":4,"state":1}` / `{"relay":4,"state":0}` |
| Relé 5 ZAP / VYP | `A5A5` / `A500` | `paU=` / `pQA=` | `{"relay":5,"state":1}` / `{"relay":5,"state":0}` |
| Relé 6 ZAP / VYP | `A6A6` / `A600` | `pqY=` / `pgA=` | `{"relay":6,"state":1}` / `{"relay":6,"state":0}` |
| Relé 7 ZAP / VYP | `A7A7` / `A700` | `p6c=` / `pwA=` | `{"relay":7,"state":1}` / `{"relay":7,"state":0}` |
| Relé 8 ZAP / VYP | `A8A8` / `A800` | `qKg=` / `qAA=` | `{"relay":8,"state":1}` / `{"relay":8,"state":0}` |
| Všetky ZAP / VYP | `AFFF` / `AF00` | `r/8=` / `rwA=` | `{"mask":255}` / `{"mask":0}` |
| Bitová maska relé | `AF<XX>` | podľa masky | `{"mask":0..255}` |
| Vyžiadať status | `D001` | `0AE=` | `{"diag":1}` |
| Vyžiadať GPS | `D002` | `0AI=` | `{"gps":1}` |
| Zapísať GPS | `D020` + lat (4 B) + lon (4 B) + alt (2 B) | podľa polohy | `{"set_gps":{"lat":48.148598,"lon":17.107748,"alt":150}}` |
| Zapnúť debug | `D011` | `0BE=` | `{"debug":1}` |
| Vypnúť debug | `D010` | `0BA=` | `{"debug":0}` |

Pre všetky relé sa prijíma aj zapnutie hodnotou `01` (napr. `A101`). V `D020` sú lat a lon int32 BE v milióntinách stupňa, alt je int16 BE v metroch.

## Tlačidlo FFRST

**Pri zapnutí:** stlačené tlačidlo vypíše provisioning kľúče na USB Serial. Podržanie nad 2 s navyše resetuje reláciu (kruhový buffer, sloty `#0–#62`). DevNonce (slot `#63`), vlastné kľúče a GPS ostanú, takže OTAA uzol sa vie znova pripojiť bez flush DevNonce v ChirpStacku. Pri ABP zariadení ho po resete v ChirpStacku znova aktivuj. Ak chceš zmazať aj DevNonce, skompiluj s `#define FFRST_WIPE_DEVNONCE`; vtedy urob v ChirpStacku flush OTAA DevNonce.

**Počas behu:** 10 s podržanie prepína debug režim. LED blikne 2× pri zapnutí a 3× pri vypnutí a na FPort 4 sa odošle status. Debug režim nemá časový limit.

## Sériové príkazy (115200 Bd, iba v debug režime)

| Príkaz | Akcia |
|---|---|
| `DIAG` | Diagnostika uzla, napájania, FRAM, RS485 a GPS |
| `KEYS` | Kľúče v JSON pre QR nálepku |
| `GPS <lat> <lon> <alt>` | Uloží polohu a odošle ju, napr. `GPS 48.148598 17.107748 150` |
| `ADDKEYS <deveui> <joineui> <appkey> <devaddr> <nwkskey> <appskey>` | Uloží vlastné kľúče (hex: 16, 16, 32, 8, 32, 32 znakov), platia po reštarte |
| `CLEARCFG` | Vymaže vlastné kľúče a GPS |

## Nastavenie LNS (ChirpStack v4)

- Región EU868, zapnutá Class C, OTAA alebo ABP podľa SW4
- Kodek z `06_ChirpStack_Codec.js` skopíruj do device profile
- Ak brána filtruje DevAddr, pre ABP s odvodenými kľúčmi povoľ `01000000-01FFFFFF`. Pre OTAA s NetID `000000` povoľ `00000000-01FFFFFF`.

## Štruktúra súborov projektu (Arduino IDE Multi-Tab)

```text
RP2040_LoRa_Meter_Node/
├── RP2040_LoRa_Meter_Node.ino   # Hlavná konfigurácia, Modbus parametre a pinout
├── 01_Identity_Keys.h           # Kryptografické odvodenie kľúčov AES-128 a QR JSON výpis
├── 02_Relays_IO.h               # Ovládanie relé pre Standard (ULN2803A) a Industry (74HC595)
├── 03_FRAM_Storage.h            # Cirkulačná FRAM pamäť a RadioLib persistence callbacky
├── 04_Meter_Power.h             # Filtrácia napätia VSYS a čítanie RS485 Modbus RTU
├── 05_LoRa_Main.h               # LoRaWAN Class C stavový automat, setup() a loop()
└── 06_ChirpStack_Codec.js       # ChirpStack v4 JavaScript Uplink/Downlink kodek
```

### Požadované knižnice v Arduino IDE
* **Jadro dosky:** `Raspberry Pi Pico/RP2040` od Earle F. Philhower, III (`v4.x` / `v6.5.0+`)
* **LoRaWAN Stack:** `RadioLib` (`v8.0.0+`)
* **Modbus RTU:** `ModbusMaster` od Doc Walkera

### Režimy čítania elektromera

Nastavenia sú na začiatku `RP2040_LoRa_Meter_Node.ino`. Zapni práve jeden režim čítania:

| Define | Použitie |
|---|---|
| `CITANIE_SIMULACIA` | Bez elektromera, posiela 77,77 kWh |
| `CITANIE_IEEE754` | Float32 input registre (napr. Eastron SDM) |
| `CITANIE_VZOREC` | Surové celočíselné registre so vzorcom (FIRN LE-03M MID) |

Adresy Modbus registrov si over v manuáli svojho elektromera.

## Príklad dekódovaného uplinku

```json
{
  "total_kwh": 77.77,
  "degraded": false
}
```
