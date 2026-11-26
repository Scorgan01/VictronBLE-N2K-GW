// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Ulrich Meine
// Web pages: status overview (/) and device configuration (/config)
// All pages are protected by HTTP Basic Auth (see otaupdate.h).
// Saving the configuration writes it to NVS and restarts the gateway.
// Scorgan - Ulrich Meine

#include "webconfig.h"

#include <math.h>

#include "config.h"
#include "otaupdate.h"
#include "victronscan.h"

static const char PAGE_HEAD[] PROGMEM = "<!DOCTYPE html><html><head><meta charset='utf-8'>"
                                        "<meta name='viewport' content='width=device-width,initial-scale=1'>"
                                        "<style>body{font-family:sans-serif;font-size:14px;margin:16px;color:#222}"
                                        "table{border-collapse:collapse;margin-bottom:16px}td,th{border:1px solid #ccc;padding:4px 6px;text-align:left}"
                                        "th{background:#eee}input,select{font-size:14px;max-width:100%}input.n{width:70px}input.t{width:150px}"
                                        "fieldset{margin-bottom:12px;border:1px solid #aaa}legend{font-weight:bold}"
                                        ".ok{color:#080}.bad{color:#c00}nav a{margin-right:12px}</style>";

static void printNav(AsyncResponseStream* r)
{
    r->print("<nav><a href='/'>Status</a><a href='/config'>Configuration</a><a href='/log'>Log</a><a href='/update'>Firmware update</a></nav>");
}

// minimal HTML escaping for user supplied strings
static String esc(const char* s)
{
    String out;
    for (const char* p = s; *p; p++) {
        switch (*p) {
        case '<': out += "&lt;"; break;
        case '>': out += "&gt;"; break;
        case '&': out += "&amp;"; break;
        case '"': out += "&quot;"; break;
        case '\'': out += "&#39;"; break;
        default: out += *p;
        }
    }
    return out;
}

static String macPretty(const char* mac)
{
    String s;
    for (int i = 0; mac[i]; i++) {
        if (i && (i % 2 == 0)) s += ':';
        s += (char)toupper(mac[i]);
    }
    return s;
}

static String fv(float v, int dec, const char* unit)
{
    return isnan(v) ? String("n/a") : String(v, dec) + " " + unit;
}

static String recordSummary(const victronble_record_t& r)
{
    switch (r.type) {
    case VICTRONBLE_DEV_BATTERY_MONITOR: {
        const victronble_battery_monitor_t& b = r.u.batmon;
        String s = fv(b.voltage, 2, "V") + ", " + fv(b.current, 2, "A") + ", SOC " + fv(b.soc, 1, "%") + ", TTG ";
        s += (b.remaining_minutes == VICTRONBLE_TTG_NA) ? String("n/a") : String(b.remaining_minutes) + " min";
        if (b.aux_mode == 0) s += ", starter " + fv(b.aux_voltage, 2, "V");
        if (b.aux_mode == 2) s += ", " + fv(b.temperature, 1, "&deg;C");
        return s;
    }
    case VICTRONBLE_DEV_SOLAR_CHARGER:
        return String(victronble_state_str(r.u.solar.state)) + ", " + fv(r.u.solar.battery_voltage, 2, "V") + ", "
            + fv(r.u.solar.battery_current, 1, "A") + ", PV " + fv(r.u.solar.pv_power, 0, "W");
    case VICTRONBLE_DEV_DCDC_CONVERTER:
        return String(victronble_state_str(r.u.dcdc.state)) + ", in " + fv(r.u.dcdc.input_voltage, 2, "V") + ", out "
            + fv(r.u.dcdc.output_voltage, 2, "V") + " " + fv(r.u.dcdc.output_current, 1, "A");
    case VICTRONBLE_DEV_AC_CHARGER:
        return String(victronble_state_str(r.u.ac.state)) + ", " + fv(r.u.ac.voltage1, 2, "V") + " " + fv(r.u.ac.current1, 1, "A");
    case VICTRONBLE_DEV_INVERTER:
        return "state " + String(r.u.inverter.state) + ", " + fv(r.u.inverter.battery_voltage, 2, "V") + ", AC "
            + fv(r.u.inverter.ac_power, 0, "W");
    default:
        return "-";
    }
}

// ---------------------------------------------------------------- status page
static void handleStatus(AsyncWebServerRequest* request)
{
    if (!webCheckAuth(request)) return;

    AsyncResponseStream* r = request->beginResponseStream("text/html");
    r->print(FPSTR(PAGE_HEAD));
    r->print("<meta http-equiv='refresh' content='5'><title>VictronGW Status</title></head><body><h1>VictronGW Status</h1>");
    printNav(r);
    r->printf("<p>Firmware %s, uptime %lu s, free heap %u bytes</p>", FW_VERSION, (unsigned long)(millis() / 1000),
        (unsigned)ESP.getFreeHeap());

    r->print("<h2>Configured devices</h2><table><tr><th>#</th><th>Name</th><th>MAC</th><th>Type</th><th>N2k inst.</th>"
             "<th>RSSI</th><th>Age</th><th>Records</th><th>Key errors</th><th>Values</th></tr>");
    for (int i = 0; i < GW_MAX_DEVICES; i++) {
        const GwDeviceCfg& d = gwConfig.dev[i];
        if (!d.enabled) continue;
        VictronDeviceState st;
        bool active = victronGetState(i, st);
        r->printf("<tr><td>%d</td><td>%s</td><td>%s</td>", i + 1, esc(d.name).c_str(), macPretty(d.mac).c_str());
        if (!active) {
            r->print("<td colspan='7' class='bad'>inactive - check MAC/key</td></tr>");
            continue;
        }
        if (!st.valid) {
            r->printf("<td>-</td><td>%u</td><td>%s</td><td colspan='2' class='bad'>no data yet</td><td>%lu</td><td>%s</td></tr>",
                d.instance, st.rxCount || st.keyErrors ? (String(st.rssi) + " dBm").c_str() : "-",
                (unsigned long)st.keyErrors, st.lastError ? victronble_strerror((victronble_err_t)st.lastError) : "");
            continue;
        }
        int32_t ageMs = (int32_t)(millis() - st.lastUpdate); // after snapshot, signed: no wrap-around
        uint32_t age = ageMs > 0 ? ageMs / 1000 : 0;
        r->printf("<td>%s</td><td>%u</td><td>%d dBm</td><td class='%s'>%lu s</td><td>%lu</td><td>%lu</td><td>%s</td></tr>",
            victronble_device_type_str(st.rec.type), d.instance, st.rssi, age > gwConfig.staleTimeoutS ? "bad" : "ok",
            (unsigned long)age, (unsigned long)st.rxCount, (unsigned long)st.keyErrors, recordSummary(st.rec).c_str());
    }
    r->print("</table>");

    VictronScanStats s;
    victronGetStats(s);
    r->printf("<p>BLE adverts: %lu, Victron adverts: %lu, decoded: %lu, duplicates: %lu, errors: %lu</p>",
        (unsigned long)s.adverts, (unsigned long)s.victronAdverts, (unsigned long)s.decoded,
        (unsigned long)s.duplicates, (unsigned long)s.errors);
    r->print("</body></html>");
    request->send(r);
}

// ---------------------------------------------------------------- config page
static void printSelect(AsyncResponseStream* r, const char* name, uint8_t value, const char* const* labels, int count)
{
    r->printf("<select name='%s'>", name);
    for (int i = 0; i < count; i++)
        r->printf("<option value='%d'%s>%s</option>", i, i == value ? " selected" : "", labels[i]);
    r->print("</select>");
}

static void handleConfigGet(AsyncWebServerRequest* request)
{
    static const char* const batTypes[] = { "Flooded", "GEL", "AGM" };
    static const char* const batChem[] = { "Lead acid", "Li-Ion / LiFePO4", "NiCad", "ZnO", "NiMH" };
    static const char* const nomVolt[] = { "6 V", "12 V", "24 V", "32 V", "62 V", "42 V", "48 V" };

    if (!webCheckAuth(request)) return;

    AsyncResponseStream* r = request->beginResponseStream("text/html");
    r->print(FPSTR(PAGE_HEAD));
    r->print("<title>VictronGW Configuration</title></head><body><h1>VictronGW Configuration</h1>");
    printNav(r);

    // Victron devices heard, but not configured
    r->print("<h2>Victron devices nearby (not configured)</h2>");
    bool any = false;
    for (int i = 0; i < VICTRON_MAX_DISCOVERED; i++) {
        VictronDiscovered dd;
        if (!victronGetDiscovered(i, dd)) continue;
        int32_t ageMs = (int32_t)(millis() - dd.lastSeen);
        uint32_t now = ageMs > 0 ? millis() : dd.lastSeen; // clamp age at 0
        if (!any) r->print("<table><tr><th>MAC</th><th>Type</th><th>RSSI</th><th>Last seen</th></tr>");
        any = true;
        r->printf("<tr><td>%s</td><td>%s</td><td>%d dBm</td><td>%lu s ago</td></tr>", macPretty(dd.mac).c_str(),
            victronble_device_type_str((victronble_device_type_t)dd.recordType), dd.rssi,
            (unsigned long)((now - dd.lastSeen) / 1000));
    }
    r->print(any ? "</table>" : "<p>none (devices need &quot;Instant readout via Bluetooth&quot; enabled in VictronConnect)</p>");

    r->print("<form method='POST' action='/config'>");
    r->printf("<fieldset><legend>NMEA2000</legend>Send interval <input class='n' name='n2k_int' value='%u'> ms &nbsp; "
              "Stop sending after <input class='n' name='stale' value='%u'> s without BLE data</fieldset>",
        gwConfig.n2kIntervalMs, gwConfig.staleTimeoutS);

    for (int i = 0; i < GW_MAX_DEVICES; i++) {
        const GwDeviceCfg& d = gwConfig.dev[i];
        char n[16];
        r->printf("<fieldset><legend>Device %d</legend>", i + 1);
        r->printf("<label><input type='checkbox' name='d%d_en' value='1'%s> enabled</label><br>", i, d.enabled ? " checked" : "");
        r->printf("Name <input class='t' name='d%d_name' maxlength='%d' value='%s'> ", i, GW_NAME_LEN - 1, esc(d.name).c_str());
        r->printf("MAC <input class='t' name='d%d_mac' value='%s' placeholder='AA:BB:CC:DD:EE:FF'><br>", i,
            macPretty(d.mac).c_str());
        r->printf("Key <input style='width:300px' name='d%d_key' maxlength='32' placeholder='%s'><br>", i,
            d.key[0] ? "(stored - leave empty to keep)" : "32 hex characters");
        r->printf("N2k instance <input class='n' name='d%d_inst' value='%u'> ", i, d.instance);
        r->printf("Aux / charged battery instance <input class='n' name='d%d_aux' value='%u'>", i, d.auxInstance);
        r->print("<br><small>Battery monitor: instance = house battery, aux = starter battery. "
                 "Chargers/inverters: instance = device, aux = battery being charged.</small>");
        r->print("<br><b>Battery (battery monitors only):</b><br>");
        r->printf("Capacity <input class='n' name='d%d_cap' value='%.0f'> Ah ", i, d.capacityAh);
        r->printf("SOH <input class='n' name='d%d_soh' value='%u'> %% ", i, d.stateOfHealth);
        snprintf(n, sizeof(n), "d%d_nv", i);
        r->print("Nominal ");
        printSelect(r, n, d.nominalVoltage, nomVolt, 7);
        r->print("<br>Type ");
        snprintf(n, sizeof(n), "d%d_bt", i);
        printSelect(r, n, d.batType, batTypes, 3);
        r->print(" Chemistry ");
        snprintf(n, sizeof(n), "d%d_ch", i);
        printSelect(r, n, d.batChemistry, batChem, 5);
        r->printf("<br>Peukert <input class='n' name='d%d_pk' value='%.2f'> ", i, d.peukertExponent);
        r->printf("Charge efficiency <input class='n' name='d%d_ce' value='%d'> %% ", i, d.chargeEfficiency);
        r->printf("Temp. coefficient <input class='n' name='d%d_tc' value='%d'> %%", i, d.tempCoefficient);
        r->print("</fieldset>");
    }
    r->print("<input type='submit' value='Save and restart'></form></body></html>");
    request->send(r);
}

static String param(AsyncWebServerRequest* request, const String& name)
{
    const AsyncWebParameter* p = request->getParam(name, true);
    return p ? p->value() : String();
}

static void handleConfigPost(AsyncWebServerRequest* request)
{
    if (!webCheckAuth(request)) return;

    GwConfig cfg = gwConfig; // start from current config (keeps stored keys)
    String errors;

    long v = param(request, "n2k_int").toInt();
    cfg.n2kIntervalMs = constrain(v, 100, 60000);
    v = param(request, "stale").toInt();
    cfg.staleTimeoutS = constrain(v, 2, 3600);

    for (int i = 0; i < GW_MAX_DEVICES; i++) {
        GwDeviceCfg& d = cfg.dev[i];
        String pre = "d" + String(i) + "_";

        d.enabled = request->hasParam(pre + "en", true) ? 1 : 0;
        String name = param(request, pre + "name");
        name.trim();
        if (name.length()) strlcpy(d.name, name.c_str(), sizeof(d.name));

        String mac = param(request, pre + "mac");
        mac.trim();
        if (mac.length() == 0) {
            d.mac[0] = '\0';
        } else if (!configNormalizeMac(mac.c_str(), d.mac)) {
            errors += "Device " + String(i + 1) + ": invalid MAC address<br>";
        }

        String key = param(request, pre + "key");
        key.trim();
        if (key.length()) {
            if (configValidKey(key.c_str())) {
                key.toLowerCase();
                strlcpy(d.key, key.c_str(), sizeof(d.key));
            } else {
                errors += "Device " + String(i + 1) + ": key must be 32 hex characters<br>";
            }
        }
        if (d.enabled && (d.mac[0] == '\0' || d.key[0] == '\0'))
            errors += "Device " + String(i + 1) + ": enabled devices need MAC and key<br>";

        d.instance = constrain(param(request, pre + "inst").toInt(), 0, 252);
        d.auxInstance = constrain(param(request, pre + "aux").toInt(), 0, 252);
        d.capacityAh = constrain(param(request, pre + "cap").toFloat(), 0.0f, 100000.0f);
        d.stateOfHealth = constrain(param(request, pre + "soh").toInt(), 0, 100);
        d.nominalVoltage = constrain(param(request, pre + "nv").toInt(), 0, 6);
        d.batType = constrain(param(request, pre + "bt").toInt(), 0, 2);
        d.batChemistry = constrain(param(request, pre + "ch").toInt(), 0, 4);
        d.peukertExponent = constrain(param(request, pre + "pk").toFloat(), 1.0f, 1.5f);
        d.chargeEfficiency = constrain(param(request, pre + "ce").toInt(), 0, 100);
        d.tempCoefficient = constrain(param(request, pre + "tc").toInt(), -100, 100);
    }

    if (errors.length()) {
        request->send(400, "text/html", String(FPSTR(PAGE_HEAD)) + "</head><body><h1>Configuration not saved</h1><p class='bad'>"
            + errors + "</p><p><a href='/config'>Back</a></p></body></html>");
        return;
    }
    if (!configSave(cfg)) {
        request->send(500, "text/plain", "Error writing configuration to NVS");
        return;
    }
    debugOutput("Configuration saved via web page. Restarting.", LogLevel::Info);
    request->send(200, "text/html", String(FPSTR(PAGE_HEAD)) + "<meta http-equiv='refresh' content='10;url=/'></head><body>"
        "<h1>Configuration saved</h1><p>Gateway restarts - this page reloads in 10 s. "
        "The WiFi access point stays up for 5 minutes after restart.</p></body></html>");
    webRequestRestart();
}

void webDefineConfigPages()
{
    myWebServer.on("/", HTTP_GET, handleStatus);
    myWebServer.on("/config", HTTP_GET, handleConfigGet);
    myWebServer.on("/config", HTTP_POST, handleConfigPost);
}
