// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Ulrich Meine
// Victron BLE "Instant Readout" receiver
// ESP32 Bluedroid passive scan -> victronble C core (victronble_decode) -> device state table
// "Not available" values are kept as NAN / VICTRONBLE_TTG_NA, so they can be sent as N/A on N2k.

#ifndef _VICTRONSCAN_H
#define _VICTRONSCAN_H

#include <Arduino.h>
#include "config.h"
#include "victronble_core.h"

#define VICTRON_MAX_DISCOVERED 8 // Victron devices heard, but not configured (shown on web page)

typedef struct {
    bool valid; // at least one record decoded
    uint32_t lastUpdate; // millis() of last decoded record
    int8_t rssi; // dBm
    uint32_t rxCount; // decoded records
    uint32_t keyErrors; // adverts from this MAC, which failed decryption (wrong key)
    int lastError; // victronble_err_t of last failed decode
    uint8_t recordType; // raw Victron record type of last advert
    victronble_record_t rec; // last decoded record
} VictronDeviceState;

typedef struct {
    char mac[GW_MAC_LEN];
    uint8_t recordType; // raw Victron record type (victronble_device_type_t)
    int8_t rssi;
    uint32_t lastSeen; // millis()
    bool reported; // already written to debug log
} VictronDiscovered;

typedef struct {
    uint32_t adverts; // all BLE adverts seen
    uint32_t victronAdverts; // Victron product adverts
    uint32_t decoded; // successfully decoded records of configured devices
    uint32_t duplicates; // repeated adverts (same nonce)
    uint32_t errors; // decode errors of configured devices
    uint32_t scanRestarts;
} VictronScanStats;

bool victronScanBegin(const GwConfig& cfg); // init BLE and register configured devices
void victronScanLoop(); // call from loop(); restarts the scan, when finished
void victronScanSetWifiActive(bool wifiActive); // reduce scan window while the WiFi AP is running
bool victronGetState(int devIdx, VictronDeviceState& out); // thread safe snapshot; false if never received
bool victronGetDiscovered(int idx, VictronDiscovered& out);
void victronMarkDiscoveredReported(int idx);
void victronGetStats(VictronScanStats& out);

#endif
