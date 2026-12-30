/*
 * ============================================================================
 * PRIEMYSELNÝ LORAWAN CLASS C UZOL — RS485 ELEKTROMER + 8× RELÉ + FRAM
 * Hardvér: Waveshare RP2040-LoRa (SX1262) + MB85RC256V (32 KB I2C FRAM)
 * Podpora: Standard Edition (ULN2803A) & Industry Edition (SPI0 + 2x 74HC595)
 * ============================================================================
 */

#include <Arduino.h>
#include <SPI.h>
#include <Wire.h>
#include <RadioLib.h>
#include <ModbusMaster.h>
#include <hardware/watchdog.h>
#include <pico/unique_id.h>

// ============================================================================
// 1. HLAVNÉ PREPÍNACIE REŽIMY FIRMVÉRU
// ============================================================================
//#define DEBUG_SERIAL // Zakomentuj v ostrej prevádzke pre max. rýchlosť bez USB výpisov
#define TEST_RELAYS_ON_BOOT // Sekvenčný test relé 1..8 (vykoná sa LEN pri studenom štarte, nie po WDT!)
// #define FRAM_STRESS_TEST_DEBUG // Odkomentuj len pre Watchdog crash stress-test FRAM pamäte

// Výber spôsobu čítania elektromera po RS485 (odkomentuj práve jeden):
#define CITANIE_SIMULACIA // Testovací režim bez elektromera (odošle 77.77 kWh na FPort 1/10)
// #define CITANIE_IEEE754 // Priame čítanie IEEE-754 Float32 (2 registre, napr. Eastron SDM)
//#define CITANIE_VZOREC // Výpočet zo surových celočíselných registrov (napr. Chint/Orno)

// ----------------------------------------------------------------------------
// [AUDIT P1] PRAHY NAPÁJANIA — LEN PRE TESTOVANIE NA STOLE (USB + Schottky dióda)
// Odkomentuj celý blok pri napájaní z USB. V ostrej prevádzke NECHAJ ZAKOMENTOVANÉ
// (platia predvolené hodnoty 4.50 / 4.58 / 4.45 / 4.58 V zo záložky 05).
// ----------------------------------------------------------------------------
#define VSYS_WARN_LOW_V    4.25f   // pod týmto prahom -> FPort 10 (powerHealthy = false)
#define VSYS_OK_LOW_V      4.33f   // od tohto prahu   -> FPort 1  (powerHealthy = true)
#define VSYS_BOOT_MIN_V    4.25f   // prah zopnutia relé pri štarte
#define RELAY_VSYS_ON_MIN  4.33f   // prah zopnutia relé na príkaz AF / A1..A8

// Voliteľné:
//#define FCNT_BOOT_RESERVE 3UL      // [AUDIT K2] rezerva FCntUp pri štarte (predvolene 3)
//#define FFRST_WIPE_DEVNONCE        // [AUDIT S4] tlačidlo FFRST zmaže aj DevNonce (pôvodné správanie)

// ============================================================================
// 2. MODBUS, LORAWAN A INTERVALOVÉ NASTAVENIA
// ============================================================================
#define MODBUS_SLAVE_ID 1
#define MODBUS_BAUDRATE 9600
#define MODBUS_REG_KWH_FORMULA 0x0000 // Adresa 0 (registre R0, R1, R2 podľa manuálu) FIRN LE-03M MID [kWh]
#define MODBUS_REG_KWH 0x0156 // IEEE754: celková činná energia (Eastron SDM)
#define MODBUS_REG_POWER 0x0012 // Register činného výkonu [W]
#define MODBUS_REG_COSPHI 0x001E // Register účinníka cos(phi)
#define MODBUS_FLOAT_WORD_SWAP false // true = prehodí poradie 16-bit slov vo Float32

#define UPLINK_INTERVAL_MS 900000UL // 15 minút (900 000 ms) pravidelný odpočet
#define COSPHI_ALARM_THRESHOLD 0.75f // Prah nízkeho účinníka cos(phi) -> FPort 10 + 24h alarm 0x30
#define POWER_MIN_FOR_ALARM_W 50.0f // Minimálny odber [W], aby sa vyhodnocoval účinník

// LoRaWAN FPort definície:
#define FPORT_NORMAL_DATA 1 // Zdravý odpočet: 4 B (Float32 BE total_kwh)
#define FPORT_ERROR_REPORT 3 // Diagnostický kód poruchy (max. 1× za 24 h): 2 B ([ErrorCode, SubCode])
#define FPORT_ONDEMAND_STATUS 4 // Rozšírený status uzla + odberu (na D001 alebo relé): 9 B
#define FPORT_DEGRADED_DATA 10 // Degradovaný odpočet (pri varovaní uzla alebo cosPhi < 0.75): 4 B
#define FPORT_GPS_LOCATION 11 // Statická GPS poloha inštalácie: 9 B (Cayenne LPP GPS)
#define FPORT_DOWNLINK_CMD 1 // Jediný povolený FPort pre príjem príkazov z LNS

// Tajný 128-bitový výrobný AES-128 Master kľúč (pred výrobou série zmeň na vlastné tajné bajty!)
static const uint8_t MASTER_AES_KEY[16] = {
  0x9E, 0x37, 0x79, 0xB9, 0x85, 0xEB, 0xCA, 0x6B,
  0xC2, 0xB2, 0xAE, 0x35, 0x27, 0xD4, 0xEB, 0x2F
};
#define LORAWAN_JOIN_EUI 0x0000000000000000ULL // Spoločný JoinEUI (AppEUI) pre OTAA

// ============================================================================
// 3. PRESNÁ PINOVÁ MAPA (Waveshare RP2040-LoRa)
// ============================================================================
#define LORA_NSS_PIN 13
#define LORA_DIO1_PIN 16
#define LORA_NRST_PIN 23
#define LORA_BUSY_PIN 18
#define LORA_ANT_SW_PIN 17
#define LORA_SCK_PIN 14
#define LORA_MOSI_PIN 15
#define LORA_MISO_PIN 24

#define RS485_TX_PIN 0
#define RS485_RX_PIN 1

#define FRAM_SDA_PIN 4
#define FRAM_SCL_PIN 5
#define FRAM_WP_PIN 22 // Externý 6.8 kOhm pull-up na 3V3 (HIGH = zamknuté)
#define FRAM_I2C_ADDR 0x50

const uint8_t RELAY_PINS[8] = { 2, 3, 6, 7, 8, 9, 10, 11 };

#define IND_SPI_SCK_PIN 2
#define IND_SPI_MOSI_PIN 3
#define IND_LATCH_PIN 6
#define IND_OE_PIN 7

#define DIP_SW1_PIN 12 // Bit 0 útlmu koaxu (+1 dB)
#define DIP_SW2_PIN 19 // Bit 1 útlmu koaxu (+2 dB)
#define DIP_SW3_PIN 20 // Bit 2 útlmu koaxu (+4 dB)
#define DIP_SW4_PIN 21 // OFF (HIGH) = ABP, ON (LOW) = OTAA

#define HW_REV_PIN 26 // HIGH = Standard, LOW (6.8k pull-down) = Industry
#define VSYS_ADC_PIN 27 // ADC1: delič 10 kOhm / 10 kOhm z VSYS (5 V)
#define BTN_FFRST_PIN 28 // Tlačidlo Format Factory Reset + Výpis kľúčov (6.8k pull-up)

#define BOARD_LED_PIN 25 // Vstavaná zelená LED na doske Wavesh

bool debugModeActive = false;

#ifdef DEBUG_SERIAL
  #define DBG_PRINT(...) do { if (Serial) Serial.print(__VA_ARGS__); } while(0)
  #define DBG_PRINTLN(...) do { if (Serial) Serial.println(__VA_ARGS__); } while(0)
  #define DBG_PRINTF(...) do { if (Serial) Serial.printf(__VA_ARGS__); } while(0)
#else
  #define DBG_PRINT(...) do { if (debugModeActive && Serial) Serial.print(__VA_ARGS__); } while(0)
  #define DBG_PRINTLN(...) do { if (debugModeActive && Serial) Serial.println(__VA_ARGS__); } while(0)
  #define DBG_PRINTF(...) do { if (debugModeActive && Serial) Serial.printf(__VA_ARGS__); } while(0)
#endif


// ============================================================================
// 4. PRIPOJENIE JEDNOTLIVÝCH MODULOV PROJEKTU
// ============================================================================
#include "01_Identity_Keys.h"
#include "02_Relays_IO.h"
#include "03_FRAM_Storage.h"
#include "04_Meter_Power.h"
#include "05_LoRa_Main.h"
