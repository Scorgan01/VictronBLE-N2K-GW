// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Ulrich Meine
// Gateway configuration: Victron devices + battery parameters + N2k settings
// Stored in ESP32 NVS, editable via web page /config, defaults from VictronSecrets.h

#ifndef _CONFIG_H
#define _CONFIG_H

#include <Arduino.h>

#define GW_MAX_DEVICES 8 // same limit as VictronBLE library
#define GW_NAME_LEN 24
#define GW_MAC_LEN 13 // 12 lower-case hex chars + '\0'
#define GW_KEY_LEN 33 // 32 hex chars + '\0'
#define GW_CONFIG_VERSION 1 // increment on any change of the structs below

typedef struct {
    uint8_t enabled; // 1 = monitor this device
    char name[GW_NAME_LEN]; // friendly name (log + web page only)
    char mac[GW_MAC_LEN]; // BLE MAC, normalized "aabbccddeeff"
    char key[GW_KEY_LEN]; // "Instant readout" AES key, 32 hex chars
    uint8_t instance; // N2k instance: battery/DC instance (battery monitor), charger/converter instance (others)
    uint8_t auxInstance; // battery monitor: instance of starter battery (aux voltage); chargers/inverters: battery instance being charged
    // battery parameters - used for battery monitors only (not delivered via BLE)
    float capacityAh; // battery capacity in Ah (PGN 127506, 127513)
    uint8_t stateOfHealth; // static SOH in percent (PGN 127506)
    uint8_t batType; // tN2kBatType: 0=flooded, 1=GEL, 2=AGM
    uint8_t batChemistry; // tN2kBatChem: 0=lead acid, 1=Li-Ion, 2=NiCad, 3=ZnO, 4=NiMH
    uint8_t nominalVoltage; // tN2kBatNomVolt: 0=6V, 1=12V, 2=24V, 3=32V, 4=62V, 5=42V, 6=48V
    int8_t tempCoefficient; // battery temperature coefficient in % (PGN 127513)
    float peukertExponent; // Peukert exponent (PGN 127513)
    int8_t chargeEfficiency; // charge efficiency factor in % (PGN 127513)
} GwDeviceCfg;

typedef struct {
    uint16_t version; // GW_CONFIG_VERSION
    uint16_t n2kIntervalMs; // N2k send period for measured values
    uint16_t staleTimeoutS; // stop sending device data, if no BLE update for this time
    GwDeviceCfg dev[GW_MAX_DEVICES];
} GwConfig;

extern GwConfig gwConfig; // active configuration

void configSetDefaults(GwConfig& cfg);
bool configLoad(GwConfig& cfg); // true = loaded from NVS; false = defaults used
bool configSave(const GwConfig& cfg);

// Helpers
bool configNormalizeMac(const char* in, char out[GW_MAC_LEN]); // accepts "AA:BB:..", "aa-bb-..", "aabb.."
bool configValidKey(const char* hex); // 32 hex chars
uint8_t configNomVoltToVolts(uint8_t nominalVoltage); // enum -> volts for display

#endif
