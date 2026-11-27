// Gateway configuration: Victron devices + battery parameters + N2k settings

#include "config.h"
#include <Preferences.h>

#include "debugoutput.h"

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
static const char* NVS_KEY_CHECK = "n2kInt"; // present = configuration has been saved once

GwConfig gwConfig;

void configSetDefaults(GwConfig& cfg)
{
    memset(&cfg, 0, sizeof(cfg));
    cfg.n2kIntervalMs = 1500; // N2K standard interval; Victron devices advertise about once per second
    cfg.staleTimeoutS = 10;
    cfg.logLevel = (uint8_t)MIN_LOG_LEVEL;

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

// NVS key of a device parameter: "d<i>_<name>" (NVS keys: max. 15 characters)
static const char* devKey(char* buf, int i, const char* name)
{
    snprintf(buf, 16, "d%d_%s", i, name);
    return buf;
}

// read a string, if the key exists (otherwise the default in 'value' stays)
static void getStr(Preferences& prefs, const char* key, char* value, size_t maxLen)
{
    if (prefs.isKey(key)) prefs.getString(key, value, maxLen);
}

bool configLoad(GwConfig& cfg)
{
    Preferences prefs;
    bool loaded = false;
    char k[16];

    configSetDefaults(cfg); // every missing key keeps its default
    if (prefs.begin(NVS_NAMESPACE, true)) { // fails, if the namespace does not exist yet
        loaded = prefs.isKey(NVS_KEY_CHECK);
        cfg.n2kIntervalMs = prefs.getUShort("n2kInt", cfg.n2kIntervalMs);
        cfg.staleTimeoutS = prefs.getUShort("stale", cfg.staleTimeoutS);
        cfg.logLevel = prefs.getUChar("logLvl", cfg.logLevel);

        for (int i = 0; i < GW_MAX_DEVICES; i++) {
            GwDeviceCfg& d = cfg.dev[i];
            d.enabled = prefs.getUChar(devKey(k, i, "en"), d.enabled);
            getStr(prefs, devKey(k, i, "name"), d.name, sizeof(d.name));
            getStr(prefs, devKey(k, i, "mac"), d.mac, sizeof(d.mac));
            getStr(prefs, devKey(k, i, "key"), d.key, sizeof(d.key));
            d.instance = prefs.getUChar(devKey(k, i, "inst"), d.instance);
            d.auxInstance = prefs.getUChar(devKey(k, i, "aux"), d.auxInstance);
            d.capacityAh = prefs.getFloat(devKey(k, i, "cap"), d.capacityAh);
            d.stateOfHealth = prefs.getUChar(devKey(k, i, "soh"), d.stateOfHealth);
            d.batType = prefs.getUChar(devKey(k, i, "bt"), d.batType);
            d.batChemistry = prefs.getUChar(devKey(k, i, "ch"), d.batChemistry);
            d.nominalVoltage = prefs.getUChar(devKey(k, i, "nv"), d.nominalVoltage);
            d.tempCoefficient = prefs.getChar(devKey(k, i, "tc"), d.tempCoefficient);
            d.peukertExponent = prefs.getFloat(devKey(k, i, "pk"), d.peukertExponent);
            d.chargeEfficiency = prefs.getChar(devKey(k, i, "ce"), d.chargeEfficiency);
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
    if (cfg.logLevel > (uint8_t)LogLevel::All) cfg.logLevel = (uint8_t)MIN_LOG_LEVEL;
    return loaded;
}

bool configSave(const GwConfig& cfg)
{
    Preferences prefs;
    bool ok = true;
    char k[16];

    if (!prefs.begin(NVS_NAMESPACE, false)) return false;
    prefs.clear(); // removes obsolete keys of older firmware versions, too

    ok &= prefs.putUShort("n2kInt", cfg.n2kIntervalMs) > 0;
    ok &= prefs.putUShort("stale", cfg.staleTimeoutS) > 0;
    ok &= prefs.putUChar("logLvl", cfg.logLevel) > 0;

    for (int i = 0; i < GW_MAX_DEVICES; i++) {
        const GwDeviceCfg& d = cfg.dev[i];
        ok &= prefs.putUChar(devKey(k, i, "en"), d.enabled) > 0;
        ok &= prefs.putString(devKey(k, i, "name"), d.name) == strlen(d.name);
        ok &= prefs.putString(devKey(k, i, "mac"), d.mac) == strlen(d.mac);
        ok &= prefs.putString(devKey(k, i, "key"), d.key) == strlen(d.key);
        ok &= prefs.putUChar(devKey(k, i, "inst"), d.instance) > 0;
        ok &= prefs.putUChar(devKey(k, i, "aux"), d.auxInstance) > 0;
        ok &= prefs.putFloat(devKey(k, i, "cap"), d.capacityAh) > 0;
        ok &= prefs.putUChar(devKey(k, i, "soh"), d.stateOfHealth) > 0;
        ok &= prefs.putUChar(devKey(k, i, "bt"), d.batType) > 0;
        ok &= prefs.putUChar(devKey(k, i, "ch"), d.batChemistry) > 0;
        ok &= prefs.putUChar(devKey(k, i, "nv"), d.nominalVoltage) > 0;
        ok &= prefs.putChar(devKey(k, i, "tc"), d.tempCoefficient) > 0;
        ok &= prefs.putFloat(devKey(k, i, "pk"), d.peukertExponent) > 0;
        ok &= prefs.putChar(devKey(k, i, "ce"), d.chargeEfficiency) > 0;
    }
    prefs.end();
    return ok;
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
