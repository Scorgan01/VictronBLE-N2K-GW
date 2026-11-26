// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Ulrich Meine
// Victron BLE "Instant Readout" receiver
// Uses the pure C core of the VictronBLE library (https://gitea.sh3d.com.au/Sh3d/VictronBLE, MIT)
// for decryption and decoding; the scan layer follows the library's ESP32 backend.
// Scorgan - Ulrich Meine

#include "victronscan.h"

#include <BLEAdvertisedDevice.h>
#include <BLEDevice.h>
#include <BLEScan.h>
#include <esp_bt.h>
#include <string>

#define SCAN_DURATION_S 5 // BLE scan restarts every few seconds (clears stack internal state)
#define SCAN_INTERVAL_MS 100
#define SCAN_WINDOW_MS 99 // nearly continuous scanning while WiFi is off
#define SCAN_WINDOW_WIFI_MS 50 // leave radio time for the WiFi access point

typedef struct {
    bool active;
    char mac[GW_MAC_LEN];
    uint8_t key[VICTRONBLE_KEY_LEN];
    bool nonceValid;
    uint16_t lastNonce;
    VictronDeviceState state;
} DeviceEntry;

static DeviceEntry devices[GW_MAX_DEVICES];
static VictronDiscovered discovered[VICTRON_MAX_DISCOVERED];
static VictronScanStats stats;
static portMUX_TYPE stateMux = portMUX_INITIALIZER_UNLOCKED; // guards devices[].state, discovered[], stats

static BLEScan* pBLEScan = nullptr;
static volatile bool scanning = false;
static bool initialized = false;

// --------------------------------------------------------------------------
// BLE task context - keep it short: no logging, no blocking
// --------------------------------------------------------------------------
static void rememberDiscovered(const char* mac, uint8_t recordType, int8_t rssi)
{
    int freeIdx = -1, oldestIdx = 0;
    uint32_t now = millis();

    taskENTER_CRITICAL(&stateMux);
    for (int i = 0; i < VICTRON_MAX_DISCOVERED; i++) {
        if (discovered[i].mac[0] == '\0') {
            if (freeIdx < 0) freeIdx = i;
            continue;
        }
        if (strcmp(discovered[i].mac, mac) == 0) {
            discovered[i].recordType = recordType;
            discovered[i].rssi = rssi;
            discovered[i].lastSeen = now;
            taskEXIT_CRITICAL(&stateMux);
            return;
        }
        if (discovered[i].lastSeen < discovered[oldestIdx].lastSeen) oldestIdx = i;
    }
    int idx = freeIdx >= 0 ? freeIdx : oldestIdx;
    strlcpy(discovered[idx].mac, mac, GW_MAC_LEN);
    discovered[idx].recordType = recordType;
    discovered[idx].rssi = rssi;
    discovered[idx].lastSeen = now;
    discovered[idx].reported = false;
    taskEXIT_CRITICAL(&stateMux);
}

static void processAdvert(const uint8_t* mfg, size_t len, const char* mac, int8_t rssi)
{
    victronble_record_t rec;

    if (!victronble_is_product_adv(mfg, len)) return;

    taskENTER_CRITICAL(&stateMux);
    stats.victronAdverts++;
    taskEXIT_CRITICAL(&stateMux);

    // record type is the byte after vendor ID (2), beacon type (1) and 3 unknown bytes
    uint8_t recordType = len > 6 ? mfg[6] : 0;

    DeviceEntry* entry = nullptr;
    for (int i = 0; i < GW_MAX_DEVICES; i++) {
        if (devices[i].active && strcmp(devices[i].mac, mac) == 0) {
            entry = &devices[i];
            break;
        }
    }
    if (!entry) {
        rememberDiscovered(mac, recordType, rssi);
        return;
    }

    // duplicate suppression: Victron increments the nonce with every data change
    uint16_t nonce = len >= 9 ? (uint16_t)(mfg[7] | (mfg[8] << 8)) : 0;
    if (entry->nonceValid && nonce == entry->lastNonce) {
        taskENTER_CRITICAL(&stateMux);
        stats.duplicates++;
        entry->state.rssi = rssi;
        taskEXIT_CRITICAL(&stateMux);
        return;
    }

    victronble_err_t err = victronble_decode(mfg, len, entry->key, &rec);

    taskENTER_CRITICAL(&stateMux);
    entry->state.recordType = recordType;
    entry->state.rssi = rssi;
    if (err == VICTRONBLE_OK) {
        entry->nonceValid = true;
        entry->lastNonce = nonce;
        entry->state.rec = rec;
        entry->state.valid = true;
        entry->state.lastUpdate = millis();
        entry->state.rxCount++;
        stats.decoded++;
    } else {
        entry->state.lastError = err;
        if (err == VICTRONBLE_ERR_KEY_MISMATCH) entry->state.keyErrors++;
        stats.errors++;
    }
    taskEXIT_CRITICAL(&stateMux);
}

class GwAdvertisedDeviceCallbacks : public BLEAdvertisedDeviceCallbacks {
    void onResult(BLEAdvertisedDevice advertisedDevice) override
    {
        taskENTER_CRITICAL(&stateMux);
        stats.adverts++;
        taskEXIT_CRITICAL(&stateMux);

        if (!advertisedDevice.haveManufacturerData()) return;
        std::string mfg = advertisedDevice.getManufacturerData();

        char mac[GW_MAC_LEN];
        if (!configNormalizeMac(advertisedDevice.getAddress().toString().c_str(), mac)) return;

        processAdvert(reinterpret_cast<const uint8_t*>(mfg.data()), mfg.length(), mac,
            (int8_t)advertisedDevice.getRSSI());
    }
};

static GwAdvertisedDeviceCallbacks scanCallbacks;

static void onScanDone(BLEScanResults results)
{
    scanning = false;
}

// --------------------------------------------------------------------------
// Application context
// --------------------------------------------------------------------------
bool victronScanBegin(const GwConfig& cfg)
{
    memset(devices, 0, sizeof(devices));
    memset(discovered, 0, sizeof(discovered));
    memset(&stats, 0, sizeof(stats));

    for (int i = 0; i < GW_MAX_DEVICES; i++) {
        const GwDeviceCfg& d = cfg.dev[i];
        if (!d.enabled || d.mac[0] == '\0') continue;
        if (!victronble_parse_key(d.key, devices[i].key)) continue; // invalid key -> device stays inactive
        strlcpy(devices[i].mac, d.mac, GW_MAC_LEN);
        devices[i].active = true;
    }

    esp_bt_controller_mem_release(ESP_BT_MODE_CLASSIC_BT); // BLE only; frees ~30kB RAM
    BLEDevice::init("");
    pBLEScan = BLEDevice::getScan();
    if (!pBLEScan) return false;

    // wantDuplicates = true: deliver every advert, don't store results inside the BLE stack
    pBLEScan->setAdvertisedDeviceCallbacks(&scanCallbacks, true);
    pBLEScan->setActiveScan(false); // passive: Victron beacons are non-connectable
    pBLEScan->setInterval(SCAN_INTERVAL_MS);
    pBLEScan->setWindow(SCAN_WINDOW_MS);

    initialized = true;
    return true;
}

void victronScanLoop()
{
    if (!initialized || scanning) return;
    pBLEScan->clearResults();
    scanning = pBLEScan->start(SCAN_DURATION_S, onScanDone, false);
    taskENTER_CRITICAL(&stateMux);
    stats.scanRestarts++;
    taskEXIT_CRITICAL(&stateMux);
}

void victronScanSetWifiActive(bool wifiActive)
{
    if (!pBLEScan) return;
    pBLEScan->setWindow(wifiActive ? SCAN_WINDOW_WIFI_MS : SCAN_WINDOW_MS); // applies on next scan start
}

bool victronGetState(int devIdx, VictronDeviceState& out)
{
    if (devIdx < 0 || devIdx >= GW_MAX_DEVICES || !devices[devIdx].active) return false;
    taskENTER_CRITICAL(&stateMux);
    out = devices[devIdx].state;
    taskEXIT_CRITICAL(&stateMux);
    return true;
}

bool victronGetDiscovered(int idx, VictronDiscovered& out)
{
    if (idx < 0 || idx >= VICTRON_MAX_DISCOVERED) return false;
    taskENTER_CRITICAL(&stateMux);
    out = discovered[idx];
    taskEXIT_CRITICAL(&stateMux);
    return out.mac[0] != '\0';
}

void victronMarkDiscoveredReported(int idx)
{
    if (idx < 0 || idx >= VICTRON_MAX_DISCOVERED) return;
    taskENTER_CRITICAL(&stateMux);
    discovered[idx].reported = true;
    taskEXIT_CRITICAL(&stateMux);
}

void victronGetStats(VictronScanStats& out)
{
    taskENTER_CRITICAL(&stateMux);
    out = stats;
    taskEXIT_CRITICAL(&stateMux);
}
