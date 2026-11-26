// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Ulrich Meine
// Gateway configuration: Victron devices + battery parameters + N2k settings
// Scorgan - Ulrich Meine

#include "config.h"
#include <Preferences.h>

#if __has_include("VictronSecrets.h")
#include "VictronSecrets.h"
#endif
#ifndef VICTRON_DEFAULT_NAME
#define VICTRON_DEFAULT_NAME "SmartShunt"
#endif
#ifndef VICTRON_DEFAULT_MAC
#define VICTRON_DEFAULT_MAC ""
#endif
#ifndef VICTRON_DEFAULT_KEY
#define VICTRON_DEFAULT_KEY ""
#endif
#ifndef VICTRON_DEFAULT_CAPACITY_AH
#define VICTRON_DEFAULT_CAPACITY_AH 100.0
#endif

static const char* NVS_NAMESPACE = "gwcfg";
static const char* NVS_KEY = "cfg";

GwConfig gwConfig;

void configSetDefaults(GwConfig& cfg)
{
    memset(&cfg, 0, sizeof(cfg));
    cfg.version = GW_CONFIG_VERSION;
    cfg.n2kIntervalMs = 1000; // Victron devices advertise about once per second
    cfg.staleTimeoutS = 10;

    for (int i = 0; i < GW_MAX_DEVICES; i++) {
        GwDeviceCfg& d = cfg.dev[i];
        snprintf(d.name, sizeof(d.name), "Device %d", i + 1);
        d.instance = (i == 0) ? 2 : 10 + i; // device 1: battery instance 2 as in the former JuncTek gateway
        d.auxInstance = (i == 0) ? 3 : 2; // device 1: starter battery = 3; others: charge house battery 2
        d.capacityAh = VICTRON_DEFAULT_CAPACITY_AH;
        d.stateOfHealth = 100;
        d.batType = 2; // AGM
        d.batChemistry = 0; // lead acid
        d.nominalVoltage = 1; // 12V
        d.tempCoefficient = 0;
        d.peukertExponent = 1.25;
        d.chargeEfficiency = 95;
    }

    // first device from VictronSecrets.h
    GwDeviceCfg& d0 = cfg.dev[0];
    strlcpy(d0.name, VICTRON_DEFAULT_NAME, sizeof(d0.name));
    if (configNormalizeMac(VICTRON_DEFAULT_MAC, d0.mac) && configValidKey(VICTRON_DEFAULT_KEY)) {
        strlcpy(d0.key, VICTRON_DEFAULT_KEY, sizeof(d0.key));
        d0.enabled = 1;
    } else {
        d0.mac[0] = '\0';
    }
}

bool configLoad(GwConfig& cfg)
{
    Preferences prefs;
    bool loaded = false;

    configSetDefaults(cfg);
    if (prefs.begin(NVS_NAMESPACE, true)) {
        GwConfig tmp;
        if (prefs.getBytesLength(NVS_KEY) == sizeof(GwConfig)
            && prefs.getBytes(NVS_KEY, &tmp, sizeof(tmp)) == sizeof(tmp)
            && tmp.version == GW_CONFIG_VERSION) {
            cfg = tmp;
            loaded = true;
        }
        prefs.end();
    }
    // make sure strings are terminated, whatever is stored
    for (int i = 0; i < GW_MAX_DEVICES; i++) {
        cfg.dev[i].name[GW_NAME_LEN - 1] = '\0';
        cfg.dev[i].mac[GW_MAC_LEN - 1] = '\0';
        cfg.dev[i].key[GW_KEY_LEN - 1] = '\0';
    }
    if (cfg.n2kIntervalMs < 100) cfg.n2kIntervalMs = 100;
    if (cfg.staleTimeoutS < 2) cfg.staleTimeoutS = 2;
    return loaded;
}

bool configSave(const GwConfig& cfg)
{
    Preferences prefs;
    if (!prefs.begin(NVS_NAMESPACE, false)) return false;
    size_t written = prefs.putBytes(NVS_KEY, &cfg, sizeof(cfg));
    prefs.end();
    return written == sizeof(cfg);
}

bool configNormalizeMac(const char* in, char out[GW_MAC_LEN])
{
    int n = 0;
    out[0] = '\0';
    if (!in) return false;
    for (const char* p = in; *p; p++) {
        if (*p == ':' || *p == '-' || *p == ' ') continue;
        if (!isxdigit((unsigned char)*p) || n >= 12) return false;
        out[n++] = tolower((unsigned char)*p);
    }
    out[n] = '\0';
    if (n != 12) {
        out[0] = '\0';
        return false;
    }
    return true;
}

bool configValidKey(const char* hex)
{
    if (!hex || strlen(hex) != 32) return false;
    for (int i = 0; i < 32; i++)
        if (!isxdigit((unsigned char)hex[i])) return false;
    return true;
}

uint8_t configNomVoltToVolts(uint8_t nominalVoltage)
{
    static const uint8_t volts[] = { 6, 12, 24, 32, 62, 42, 48 };
    return nominalVoltage < sizeof(volts) ? volts[nominalVoltage] : 0;
}
