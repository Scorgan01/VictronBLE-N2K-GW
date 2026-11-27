// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Ulrich Meine
// Web pages: status overview (/) and device configuration (/config)
// All pages are protected by HTTP Basic Auth (see otaupdate.h).
// Saving the configuration writes it to NVS and restarts the gateway.
// Scorgan - Ulrich Meine

#include "webconfig.h"

#include <math.h>

#include "config.h"
#include "n2ksender.h"
#include "otaupdate.h"
#include "victronscan.h"

// common head and style of all pages; headlines keep fixed sizes, text 16 px
static const char PAGE_HEAD[] PROGMEM = "<!DOCTYPE html><html><head><meta charset='utf-8'>"
                                        "<meta name='viewport' content='width=device-width,initial-scale=1'>"
                                        "<style>body{font-family:sans-serif;font-size:16px;margin:16px;color:#222;background:#fff}"
                                        "h1{font-size:28px;margin:8px 0 14px}h2{font-size:21px;margin:22px 0 10px}"
                                        "table{border-collapse:collapse;margin-bottom:16px}td,th{border:1px solid #ccc;padding:5px 8px;text-align:left}"
                                        "th{background:#eee}table.kv th{font-weight:normal;background:#f6f6f6}"
                                        "input,select{font-size:16px;max-width:100%}input.n{width:80px}input.t{width:190px}input.k{width:340px}"
                                        "input[type=submit]{padding:6px 18px}small{font-size:14px;color:#555}"
                                        "fieldset{margin-bottom:14px;border:1px solid #aaa;border-radius:4px;padding:10px 14px;max-width:860px;box-sizing:border-box}"
                                        "fieldset.dev{background:#f0f0f0}legend{font-weight:bold;padding:0 4px}"
                                        ".g{display:grid;grid-template-columns:150px 250px 240px auto;gap:10px 14px;align-items:center}"
                                        ".g .w{grid-column:2/-1}.g .r{grid-column:1/-1}"
                                        ".opt{display:contents}.en:not(:checked)~.opt{display:none}.g input.en{justify-self:start}"
                                        "@media(max-width:640px){.g{grid-template-columns:max-content 1fr}.g .w{grid-column:2}}"
                                        ".ok{color:#080}.bad{color:#c00}"
                                        "nav{margin:0 0 18px}nav a{display:inline-block;padding:6px 14px;margin:0 6px 6px 0;"
                                        "border:1px solid #888;border-radius:5px;background:#f4f4f4;color:#036;text-decoration:none}"
                                        "nav a:hover{background:#e0e8f0}nav a.act{background:#036;border-color:#036;color:#fff}"
                                        "#log{height:70vh;overflow:auto;border:1px solid #ccc;padding:6px;font:12px monospace;white-space:pre-wrap}"
                                        ".bar{max-width:420px;background:#e0e0e0;border-radius:6px;margin:12px 0}"
                                        "#prg{width:0%;background:#2196F3;color:#fff;text-align:center;border-radius:6px;padding:2px 0}"
                                        // update page: white boxes on the grey upload box
                                        ".up input[type=file],.up .bar,.up #msg{display:block;box-sizing:border-box;width:100%;max-width:420px;"
                                        "background:#fff;border:1px solid #aaa;border-radius:6px}"
                                        ".up input[type=file]{padding:8px}.up .bar{padding:3px}.up #msg{padding:8px;min-height:2.6em;margin:12px 0 4px}"
                                        "</style>";

void webBeginPage(Print* r, const char* title, WebPage active, const char* extraHead)
{
    static const char* const items[][2] = {
        { "/", "Status" }, { "/config", "Configuration" }, { "/log", "Log" }, { "/update", "Firmware update" }
    };

    r->print(FPSTR(PAGE_HEAD));
    r->printf("%s<title>VictronGW %s</title></head><body><h1>VictronGW %s</h1><nav>", extraHead, title, title);
    for (int i = 0; i < 4; i++)
        r->printf("<a href='%s'%s>%s</a>", items[i][0], i == (int)active ? " class='act'" : "", items[i][1]);
    r->print("</nav>");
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

// ---------------------------------------------------------------- chunked page output
// Print target collecting one page part in a String
class StringPrint : public Print {
public:
    String s;
    size_t write(uint8_t c) override { return s.concat((char)c) ? 1 : 0; }
    size_t write(const uint8_t* buf, size_t len) override { return s.concat((const char*)buf, len) ? len : 0; }
};

// Send a page in parts as chunked response: only one part is held in RAM at a time.
// A stream response would buffer the whole page and grow its buffer with every write
// (new block + copy) -> out of memory for the config page (~30 kB) with BLE and WiFi running.
// printPart(r, part) writes part number 'part' and returns true, if more parts follow.
// It runs later in the async_tcp task, when the client is ready for more data.
static void sendChunked(AsyncWebServerRequest* request, bool (*printPart)(Print* r, int part))
{
    struct State {
        StringPrint buf;
        size_t pos = 0;
        int part = 0;
        bool last = false;
    };
    std::shared_ptr<State> st = std::make_shared<State>();

    request->send(request->beginChunkedResponse("text/html", [st, printPart](uint8_t* out, size_t maxLen, size_t index) -> size_t {
        (void)index;
        while (st->pos >= st->buf.s.length()) { // current part completely sent -> next part
            if (st->last) return 0; // end of response
            st->buf.s = "";
            st->pos = 0;
            st->last = !printPart(&st->buf, st->part++);
        }
        size_t n = std::min(maxLen, (size_t)(st->buf.s.length() - st->pos));
        memcpy(out, st->buf.s.c_str() + st->pos, n);
        st->pos += n;
        return n;
    }));
}

// ---------------------------------------------------------------- status page
// status page parts: 0 = head; 1..GW_MAX_DEVICES = one device row (empty, if disabled); then gateway table
static bool printStatusPart(Print* r, int part)
{
    if (part == 0) {
        webBeginPage(r, "Status", WebPage::Status, "<meta http-equiv='refresh' content='5'>");
        r->print("<h2>Configured devices</h2><table><tr><th>#</th><th>Name</th><th>MAC</th><th>Type</th><th>N2k inst.</th>"
                 "<th>RSSI</th><th>Age</th><th>Records</th><th>Key errors</th><th>Values</th></tr>");
        return true;
    }
    if (part <= GW_MAX_DEVICES) {
        int i = part - 1;
        const GwDeviceCfg& d = gwConfig.dev[i];
        if (!d.enabled) return true;
        VictronDeviceState st;
        bool active = victronGetState(i, st);
        r->printf("<tr><td>%d</td><td>%s</td><td>%s</td>", i + 1, esc(d.name).c_str(), macPretty(d.mac).c_str());
        if (!active) {
            r->print("<td colspan='7' class='bad'>inactive - check MAC/key</td></tr>");
            return true;
        }
        if (!st.valid) {
            r->printf("<td>-</td><td>%u</td><td>%s</td><td colspan='2' class='bad'>no data yet</td><td>%lu</td><td>%s</td></tr>",
                d.instance, st.rxCount || st.keyErrors ? (String(st.rssi) + " dBm").c_str() : "-",
                (unsigned long)st.keyErrors, st.lastError ? victronble_strerror((victronble_err_t)st.lastError) : "");
            return true;
        }
        int32_t ageMs = (int32_t)(millis() - st.lastUpdate); // after snapshot, signed: no wrap-around
        uint32_t age = ageMs > 0 ? ageMs / 1000 : 0;
        r->printf("<td>%s</td><td>%u</td><td>%d dBm</td><td class='%s'>%lu s</td><td>%lu</td><td>%lu</td><td>%s</td></tr>",
            victronble_device_type_str(st.rec.type), d.instance, st.rssi, age > gwConfig.staleTimeoutS ? "bad" : "ok",
            (unsigned long)age, (unsigned long)st.rxCount, (unsigned long)st.keyErrors, recordSummary(st.rec).c_str());
        return true;
    }
    r->print("</table>");

    VictronScanStats s;
    victronGetStats(s);
    uint32_t up = millis() / 1000;
    r->print("<h2>Gateway</h2><table class='kv'>");
    r->printf("<tr><th>Firmware</th><td>%s</td></tr>", FW_VERSION);
    r->printf("<tr><th>Uptime</th><td>%lu d %02lu:%02lu:%02lu</td></tr>", (unsigned long)(up / 86400),
        (unsigned long)(up / 3600 % 24), (unsigned long)(up / 60 % 60), (unsigned long)(up % 60));
    r->printf("<tr><th>Free heap</th><td>%u bytes (largest block %u)</td></tr>", (unsigned)ESP.getFreeHeap(),
        (unsigned)ESP.getMaxAllocHeap());
    r->printf("<tr><th>BLE adverts (all)</th><td>%lu</td></tr>", (unsigned long)s.adverts);
    r->printf("<tr><th>Victron adverts</th><td>%lu</td></tr>", (unsigned long)s.victronAdverts);
    r->printf("<tr><th>Decoded records</th><td>%lu</td></tr>", (unsigned long)s.decoded);
    r->printf("<tr><th>Duplicates (same nonce)</th><td>%lu</td></tr>", (unsigned long)s.duplicates);
    r->printf("<tr><th>Decode errors</th><td>%lu</td></tr>", (unsigned long)s.errors);
    r->printf("<tr><th>BLE scan restarts</th><td>%lu</td></tr>", (unsigned long)s.scanRestarts);
    r->print("</table>");

    r->print("<h2>NMEA2000 messages</h2><table><tr><th>PGN</th><th>Message</th><th>Sent</th><th>Failed</th></tr>");
    N2kTxStats t;
    for (int i = 0; n2kGetTxStats(i, t); i++) {
        r->printf("<tr><td>%lu</td><td>%s</td><td>%lu</td><td%s>%lu</td></tr>", t.pgn, t.name, (unsigned long)t.sent,
            t.failed ? " class='bad'" : "", (unsigned long)t.failed);
    }
    r->print("</table></body></html>");
    return false;
}

static void handleStatus(AsyncWebServerRequest* request)
{
    if (!webCheckAuth(request)) return;
    sendChunked(request, printStatusPart);
}

// ---------------------------------------------------------------- config page
static void printSelect(Print* r, const char* name, uint8_t value, const char* const* labels, int count)
{
    r->printf("<select name='%s'>", name);
    for (int i = 0; i < count; i++)
        r->printf("<option value='%d'%s>%s</option>", i, i == value ? " selected" : "", labels[i]);
    r->print("</select>");
}

static const char* const batTypes[] = { "Flooded", "GEL", "AGM" };
static const char* const batChem[] = { "Lead acid", "Li-Ion / LiFePO4", "NiCad", "ZnO", "NiMH" };
static const char* const nomVolt[] = { "6 V", "12 V", "24 V", "32 V", "62 V", "42 V", "48 V" };

// config page parts: 0 = head, nearby devices, NMEA2000; 1..GW_MAX_DEVICES = device boxes; then form end
static bool printConfigPart(Print* r, int part)
{
    if (part >= 1 && part <= GW_MAX_DEVICES) {
        int i = part - 1;
        const GwDeviceCfg& d = gwConfig.dev[i];
        char n[16];
        // record type is sent unencrypted -> known after the first advert, even with a wrong key
        VictronDeviceState st;
        uint8_t type = victronGetState(i, st) ? st.recordType : VICTRONBLE_DEV_UNKNOWN;
        // battery fields, unless the device is identified as one without battery data
        bool battery = type == VICTRONBLE_DEV_UNKNOWN || type == VICTRONBLE_DEV_BATTERY_MONITOR;
        r->printf("<fieldset class='dev'><legend>Device %d%s%s</legend><div class='g'>", i + 1,
            type != VICTRONBLE_DEV_UNKNOWN ? " &ndash; " : "",
            type != VICTRONBLE_DEV_UNKNOWN ? victronble_device_type_str((victronble_device_type_t)type) : "");
        // checkbox is a direct grid item: the following .opt block (all other parameters) is hidden by CSS,
        // while it is unchecked; hidden fields are still submitted -> stored MAC/key/... are kept
        r->printf("<label>Enabled</label><input class='en w' type='checkbox' name='d%d_en' value='1'%s>", i,
            d.enabled ? " checked" : "");
        r->printf("<label>Name</label><div class='w'><input class='t' name='d%d_name' maxlength='%d' value='%s'></div>", i,
            GW_NAME_LEN - 1, esc(d.name).c_str());
        r->print("<div class='opt'>");
        r->printf("<label>MAC</label><div class='w'><input class='t' name='d%d_mac' value='%s' placeholder='AA:BB:CC:DD:EE:FF'></div>", i,
            macPretty(d.mac).c_str());
        r->printf("<label>Key</label><div class='w'><input class='k' name='d%d_key' maxlength='32' placeholder='%s'></div>", i,
            d.key[0] ? "(stored - leave empty to keep)" : "32 hex characters");
        r->printf("<label>N2k instance</label><div><input class='n' name='d%d_inst' value='%u'></div>", i, d.instance);
        r->printf("<label>Aux / charged battery instance</label><div><input class='n' name='d%d_aux' value='%u'></div>", i,
            d.auxInstance);
        r->print("<small class='r'>Battery monitor: instance = house battery, aux = starter battery. "
                 "Chargers/inverters: instance = device, aux = battery being charged.</small>");
        // no battery part for devices identified without battery data (smaller page); without these fields
        // the POST keeps the stored battery values (see handleConfigPost)
        if (!battery) {
            r->print("</div></div></fieldset>"); // .opt, .g
            return true;
        }
        r->printf("<b class='r'>Battery%s</b>", type == VICTRONBLE_DEV_UNKNOWN ? " <small>(battery monitors only)</small>" : "");
        r->printf("<label>Capacity</label><div><input class='n' name='d%d_cap' value='%.0f'> Ah</div>", i, d.capacityAh);
        r->printf("<label>SOH</label><div><input class='n' name='d%d_soh' value='%u'> %%</div>", i, d.stateOfHealth);
        r->print("<label>Nominal voltage</label><div>");
        snprintf(n, sizeof(n), "d%d_nv", i);
        printSelect(r, n, d.nominalVoltage, nomVolt, 7);
        r->print("</div><label>Type</label><div>");
        snprintf(n, sizeof(n), "d%d_bt", i);
        printSelect(r, n, d.batType, batTypes, 3);
        r->print("</div><label>Chemistry</label><div>");
        snprintf(n, sizeof(n), "d%d_ch", i);
        printSelect(r, n, d.batChemistry, batChem, 5);
        r->print("</div>");
        r->printf("<label>Peukert</label><div><input class='n' name='d%d_pk' value='%.2f'></div>", i, d.peukertExponent);
        r->printf("<label>Charge efficiency</label><div><input class='n' name='d%d_ce' value='%d'> %%</div>", i,
            d.chargeEfficiency);
        r->printf("<label>Temp. coefficient</label><div><input class='n' name='d%d_tc' value='%d'> %%</div>", i,
            d.tempCoefficient);
        r->print("</div></div></fieldset>"); // .opt, .g
        return true;
    }
    if (part > GW_MAX_DEVICES) {
        r->print("<input type='submit' value='Save and restart'></form></body></html>");
        return false;
    }

    webBeginPage(r, "Configuration", WebPage::Config);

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
    // fields in a grid of label / input pairs (2 pairs per row, 1 on small screens) -> aligned inputs
    static const char* const logLevels[] = { "Off", "Fatal", "Error", "Warn", "Info", "Debug", "Trace", "All" };
    r->printf("<fieldset><legend>Gateway</legend><div class='g'>"
              "<label>N2k send interval</label><div><input class='n' name='n2k_int' value='%u'> ms</div>"
              "<label>Stop sending after</label><div><input class='n' name='stale' value='%u'> s without BLE data</div>"
              "<label>Log level</label><div class='w'>",
        gwConfig.n2kIntervalMs, gwConfig.staleTimeoutS);
    printSelect(r, "loglvl", gwConfig.logLevel, logLevels, 8);
    r->print(" <small>Serial and web log</small></div></div></fieldset>");

    return true;
}

static void handleConfigGet(AsyncWebServerRequest* request)
{
    if (!webCheckAuth(request)) return;
    sendChunked(request, printConfigPart);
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
    if (request->hasParam("loglvl", true)) cfg.logLevel = constrain(param(request, "loglvl").toInt(), 0, (int)LogLevel::All);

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
        // battery fields are only on the page for identified battery monitors -> otherwise keep stored values
        if (request->hasParam(pre + "cap", true)) {
            d.capacityAh = constrain(param(request, pre + "cap").toFloat(), 0.0f, 100000.0f);
            d.stateOfHealth = constrain(param(request, pre + "soh").toInt(), 0, 100);
            d.nominalVoltage = constrain(param(request, pre + "nv").toInt(), 0, 6);
            d.batType = constrain(param(request, pre + "bt").toInt(), 0, 2);
            d.batChemistry = constrain(param(request, pre + "ch").toInt(), 0, 4);
            d.peukertExponent = constrain(param(request, pre + "pk").toFloat(), 1.0f, 1.5f);
            d.chargeEfficiency = constrain(param(request, pre + "ce").toInt(), 0, 100);
            d.tempCoefficient = constrain(param(request, pre + "tc").toInt(), -100, 100);
        }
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
