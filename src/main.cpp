/* SPDX-License-Identifier: GPL-3.0-or-later
   VictronBLE-N2K-GW - Victron BLE to NMEA2000 gateway
   Copyright (C) 2026 Ulrich Meine

   This program is free software: you can redistribute it and/or modify
   it under the terms of the GNU General Public License as published by
   the Free Software Foundation, either version 3 of the License, or
   (at your option) any later version.

   This program is distributed in the hope that it will be useful,
   but WITHOUT ANY WARRANTY; without even the implied warranty of
   MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
   GNU General Public License for more details.

   You should have received a copy of the GNU General Public License
   along with this program.  If not, see <https://www.gnu.org/licenses/>. */

/* Reads Victron Energy devices via Bluetooth LE "Instant Readout" advertisements and converts the data to NMEA2000.
   Primary device: Victron SmartShunt / BMV battery monitor. Also supported: SmartSolar MPPT, Orion DC-DC,
   Blue Smart AC chargers, Phoenix / Multi RS / VE.Bus inverters (all record types decoded by the victronble library).
   Creates N2k messages: 127508 - battery status, 127506 - DC detailed status, 127513 - battery configuration,
                         127507 - charger status, 127750 - converter status, (126996 - product info)
   Designed for M5Stack Atom Lite ESP32 processor + M5Stack CAN Unit.

   Uses the great work of Timo Lappalainen and his NMEA 2000 libraries: https://github.com/ttlappalainen
   All N2k handling uses code by AK-Homberger: https://github.com/AK-Homberger
   Victron BLE decoding uses the VictronBLE library by Scott Penrose: https://gitea.sh3d.com.au/Sh3d/VictronBLE
   OTA web update leverages the example from ArduinoOTA Library and work from Rui Santos for adjustments to work with WiFi AP: http://randomnerdtutorials.com
   OTA web page design was inspired by: https://lastminuteengineers.com/esp32-ota-web-updater-arduino-ide/

   Build flags (platformio.ini): DEBUG, ESP32_CAN_TX_PIN, ESP32_CAN_RX_PIN, USE_N2K_CAN, FW_VERSION

   Web interface (WiFi AP, active for 5 minutes after start; long press the Atom button to re-open it):
     http://victrongw.local/        status   (HTTP Basic Auth, see otaupdate.h)
     http://victrongw.local/config  Victron devices (MAC, key), battery parameters, N2k instances
     http://victrongw.local/log     debug log (WebSocket)
     http://victrongw.local/update  firmware update */

#include <Arduino.h>
#include <N2kMessages.h>
#include <NMEA2000_CAN.h> // This will automatically choose correct CAN library and create suitable NMEA2000 object
#include <Preferences.h>

#include "config.h" // gateway configuration in NVS
#include "debugoutput.h" // standardized debug messages to Serial
#include "n2ksender.h" // Victron record -> N2k PGNs
#include "otaupdate.h" // all parameter and functions for WiFi access point and OTA update
#include "victronscan.h" // Victron BLE receiver
#include "webconfig.h" // status and configuration web pages

#ifndef FW_VERSION
#define FW_VERSION "1.0.0"
#endif

// M5 Atom Lite GPIO settings (CAN pins: see build_flags in platformio.ini)
#define BUTTON_PIN 39 // Atom Lite button, active low (external pull-up)
#define LED_PIN 27 // Atom Lite SK6812 RGB LED
#define BUTTON_LONG_PRESS_MS 2000 // long press re-opens the WiFi access point

#define N2K_LOAD_LEVEL 1 // Device power load on N2k bus in multiples of 50mA
#define N2K_BATCONF_PERIOD 10000 // PGN 127513 battery configuration (static) every 10 s
#define WIFI_AP_TIMEOUT 300 // time limit in seconds for WiFi AP shutdown
#define STATS_LOG_PERIOD 60000 // BLE statistics in log every 60 s
#define BLE_LOG_PERIOD 100 // check for new BLE records / devices to log every 100 ms
#define LOOP_DELAY_MS 1 // pause per loop pass: frees core 1; keep small, N2k CAN RX queue fills in ~20-70 ms on a busy bus


int NodeAddress; // To store last N2k device node address
Preferences preferences; // Nonvolatile storage on ESP32 - to store LastDeviceAddress
tN2kSyncScheduler DeviceScheduler[GW_MAX_DEVICES]; // one per device, staggered over the send period (set in setup)
tN2kSyncScheduler BatConfScheduler(false, N2K_BATCONF_PERIOD, 700); // scheduler for static battery configuration

unsigned long startTime, loopTime, timeout; // timer variables for timeout of OTA WiFi AP
bool OtaWifiAPUP; // Indicator for running OTA WiFi access point
bool deviceFresh[GW_MAX_DEVICES]; // device delivered data within stale timeout (for change logging)
uint32_t lastLoggedRx[GW_MAX_DEVICES]; // rxCount of last logged record per device
unsigned char n2kSID[GW_MAX_DEVICES]; // sequence ID per device, groups the PGNs of one send cycle

void OnN2kOpen();
void CheckN2kSourceAddressChange();
bool HandleN2kISORequest(unsigned long RequestedPGN, unsigned char Requester, int DeviceIndex);
void SendN2kDeviceData(int i);
bool SendN2kBatteryConfig();
bool StartWifiAP();
void CheckWifiAPTimeout();
void CheckButton();
void LogBLEActivity();
void UpdateStatusLed();

//-------------------------------------------------------------------------------------
//   setup
//-------------------------------------------------------------------------------------
void setup()
{
    uint8_t chipid[6];
    uint32_t id = 0;
    int i = 0;

#ifdef DEBUG
    Serial.begin(115200); // Activate debugging via serial monitor
    delay(100);
#endif
    debugOutput("Setup: Starting Programm... Firmware " FW_VERSION, LogLevel::Info);

    pinMode(BUTTON_PIN, INPUT);
    neopixelWrite(LED_PIN, 0, 0, 20); // blue: starting

    // Load gateway configuration from NVS
    if (configLoad(gwConfig)) {
        debugOutput("Setup: Configuration loaded from NVS.", LogLevel::Info);
    } else {
        debugOutput("Setup: No stored configuration - using defaults. Configure devices at http://" + String(WIFI_HOST) + ".local/config", LogLevel::Warn);
    }
    setLogLevel((LogLevel)gwConfig.logLevel);
    debugOutput(String("Setup: Log level ") + logLevelName((LogLevel)gwConfig.logLevel), LogLevel::Info);
    int enabledDevices = 0;
    for (i = 0; i < GW_MAX_DEVICES; i++) {
        const GwDeviceCfg& d = gwConfig.dev[i];
        if (!d.enabled) continue;
        enabledDevices++;
        debugOutput("Setup: Device " + String(i + 1) + ": " + String(d.name) + ", MAC " + String(d.mac) + ", N2k instance "
                + String(d.instance) + "/" + String(d.auxInstance) + ", capacity " + String(d.capacityAh, 0) + " Ah",
            LogLevel::Info);
    }
    if (enabledDevices == 0) debugOutput("Setup: No Victron device configured.", LogLevel::Warn);

    // Start Victron BLE receiver
    if (victronScanBegin(gwConfig)) {
        debugOutput("Setup: Victron BLE scanner started.", LogLevel::Info);
    } else {
        debugOutput("Setup: Error starting Victron BLE scanner.", LogLevel::Fatal);
    }

    // WebSocket event for message logging
    myLogWebSocket.onEvent(onWsEvent);
    myWebServer.addHandler(&myLogWebSocket);
    otaDefineOTAWebSite();
    webDefineConfigPages();

    // Setup WiFi access point
    OtaWifiAPUP = false;
    StartWifiAP();

    // Device serial number: factory-programmed base MAC address in eFuse of the Atom Lite
    esp_efuse_mac_get_default(chipid);
    char serialNumber[13]; // 12 hex chars + '\0'
    snprintf(serialNumber, sizeof(serialNumber), "%02X%02X%02X%02X%02X%02X",
        chipid[0], chipid[1], chipid[2], chipid[3], chipid[4], chipid[5]);
    debugOutput("Setup: Device serial number: " + String(serialNumber), LogLevel::Info);

    // generate unique id for N2k device information (21 bit)
    for (i = 0; i < 6; i++)
        id += (chipid[i] << (7 * i));
    id &= 0x1FFFFF;

    NMEA2000.SetProductInformation(
        serialNumber, // Manufacturer's Model serial code; ESP32 MAC address of the M5Stack Atom Lite (copied by library)
        101, // Manufacturer's product code
        "Victron BLE GW", // Manufacturer's Model ID
        FW_VERSION, // Manufacturer's Software version code
        "1.0.0", // Manufacturer's Model version
        N2K_LOAD_LEVEL, // Device power load on N2k bus
        0xffff, // N2k version - unset
        0xff // certification level - unset
    );
    NMEA2000.SetDeviceInformation(
        id, // Unique number. Use e.g. Serial number.
        170, // Device function=Battery:reports battery status. See codes on http://www.nmea.org/Assets/20120726%20nmea%202000%20class%20&%20function%20codes%20v%202.00.pdf
        35, // Device class=Electrical generation. See codes on  http://www.nmea.org/Assets/20120726%20nmea%202000%20class%20&%20function%20codes%20v%202.00.pdf
        2045 // Just choosen free from code list on https://actisense.com/nmea-zertifizierte-produktanbieter or http://www.nmea.org/Assets/20121020%20nmea%202000%20registration%20list.pdf
    );

    // Uncomment 3 rows below to see, what device will send to bus
    // NMEA2000.SetForwardStream(&Serial);  // PC output on due programming port
    // NMEA2000.SetForwardType(tNMEA2000::fwdt_Text); // Show in clear text. Leave uncommented for default Actisense format.
    // NMEA2000.SetForwardOwnMessages();

    preferences.begin("nvs", false); // Open nonvolatile storage (nvs)
    NodeAddress = preferences.getInt("LastNodeAddress", 37); // Read stored last NodeAddress, default 37
    preferences.end();

    NMEA2000.SetMode(tNMEA2000::N2km_NodeOnly, NodeAddress); // Set to N2km_ListenAndNode, if you want to see all traffic on bus
    NMEA2000.ExtendTransmitMessages(N2kTransmitMessages);
    NMEA2000.SetN2kCANSendFrameBufSize(80); // several devices x several PGNs per send cycle; fast packets need multiple frames
    NMEA2000.SetOnOpen(OnN2kOpen);
    NMEA2000.SetISORqstHandler(HandleN2kISORequest); // answer requests for PGN 127513

    // spread the devices evenly over the send period: avoids one long frame burst per cycle
    for (i = 0; i < GW_MAX_DEVICES; i++) {
        DeviceScheduler[i].SetPeriodAndOffset(gwConfig.n2kIntervalMs, 500 + (uint32_t)i * gwConfig.n2kIntervalMs / GW_MAX_DEVICES);
        DeviceScheduler[i].Disable(); // started in OnN2kOpen()
    }

    debugOutput("Setup: N2k node address = " + String(NodeAddress), LogLevel::Info);
    if (NMEA2000.Open()) {
        debugOutput("Setup: Opened N2k stream.", LogLevel::Info);
    } else {
        debugOutput("Setup: Error opening N2k stream.", LogLevel::Error);
    };
}

//-------------------------------------------------------------------------------------
//    Main loop
//-------------------------------------------------------------------------------------
void loop()
{
    static uint32_t lastBLELog = 0;

    CheckWifiAPTimeout();
    CheckButton();

    victronScanLoop(); // (re)start BLE scan; data arrives in the BLE task
    if (millis() - lastBLELog >= BLE_LOG_PERIOD) { // logging only - no need to poll the device table on every pass
        lastBLELog = millis();
        LogBLEActivity();
    }

    for (int i = 0; i < GW_MAX_DEVICES; i++) {
        if (DeviceScheduler[i].IsTime()) {
            SendN2kDeviceData(i);
            DeviceScheduler[i].UpdateNextTime();
        }
    }
    if (BatConfScheduler.IsTime()) {
        SendN2kBatteryConfig();
        BatConfScheduler.UpdateNextTime();
    }

    NMEA2000.ParseMessages();
    CheckN2kSourceAddressChange();

    // web socket processing
    myLogWebSocket.cleanupClients();
    otaHandleRestart();
    UpdateStatusLed();

    delay(LOOP_DELAY_MS);
}

// Send N2k messages for device i, if enabled and with fresh BLE data (called in its own time slot)
void SendN2kDeviceData(int i)
{
    const GwDeviceCfg& d = gwConfig.dev[i];
    VictronDeviceState st;
    if (!d.enabled || !victronGetState(i, st) || !st.valid) return;

    // age after the snapshot: the BLE task may update lastUpdate at any time (signed -> no wrap-around)
    int32_t age = (int32_t)(millis() - st.lastUpdate);
    bool fresh = age < (int32_t)gwConfig.staleTimeoutS * 1000;
    if (fresh != deviceFresh[i]) {
        deviceFresh[i] = fresh;
        if (fresh) {
            debugOutput(String(d.name) + ": receiving data (" + victronble_device_type_str(st.rec.type) + ")", LogLevel::Info);
        } else {
            debugOutput(String(d.name) + ": no BLE data for " + String(gwConfig.staleTimeoutS) + " s - N2k output stopped", LogLevel::Warn);
        }
    }
    if (!fresh) return;

    n2kSendDeviceData(d, st, n2kSID[i]);
    debugOutput("Sent next N2k message set.", LogLevel::Debug);
    n2kSID[i] = (n2kSID[i] + 1) % 253; // 253..255 are reserved
}

// Send static battery configuration (PGN 127513) for battery monitors with fresh data; false, if none
bool SendN2kBatteryConfig()
{
    bool sent = false;

    for (int i = 0; i < GW_MAX_DEVICES; i++) {
        VictronDeviceState st;
        if (!deviceFresh[i] || !victronGetState(i, st)) continue;
        if (st.rec.type == VICTRONBLE_DEV_BATTERY_MONITOR) {
            n2kSendBatteryConfig(gwConfig.dev[i]);
            sent = true;
        }
    }
    return sent;
}

// Call back for ISO requests of PGNs the library does not handle itself. See NMEA2000.SetISORqstHandler() in setup()
// true = handled; false -> the library answers an addressed request with NAK
bool HandleN2kISORequest(unsigned long RequestedPGN, unsigned char Requester, int DeviceIndex)
{
    (void)Requester; // answer is broadcast, like the periodic message
    (void)DeviceIndex;
    if (RequestedPGN == 127513L) return SendN2kBatteryConfig();
    return false;
}

// Log newly decoded records, unknown Victron devices and BLE statistics
void LogBLEActivity()
{
    static uint32_t lastStats = 0;

    for (int i = 0; i < GW_MAX_DEVICES; i++) {
        VictronDeviceState st;
        if (!gwConfig.dev[i].enabled || !victronGetState(i, st)) continue;
        if (st.valid && st.rxCount != lastLoggedRx[i]) {
            lastLoggedRx[i] = st.rxCount;
            n2kLogDeviceData(gwConfig.dev[i], st);
        }
    }

    for (int i = 0; i < VICTRON_MAX_DISCOVERED; i++) {
        VictronDiscovered dd;
        if (victronGetDiscovered(i, dd) && !dd.reported) {
            debugOutput("Victron device found (not configured): MAC " + String(dd.mac) + ", type "
                    + victronble_device_type_str((victronble_device_type_t)dd.recordType) + ", RSSI " + String(dd.rssi) + " dBm",
                LogLevel::Info);
            victronMarkDiscoveredReported(i);
        }
    }

    if (millis() - lastStats > STATS_LOG_PERIOD) {
        lastStats = millis();
        VictronScanStats s;
        victronGetStats(s);
        debugOutput("BLE adverts: " + String(s.adverts) + ", Victron: " + String(s.victronAdverts) + ", decoded: "
                + String(s.decoded) + ", errors: " + String(s.errors) + ", free heap: " + String(ESP.getFreeHeap()),
            LogLevel::Debug);
        for (int i = 0; i < GW_MAX_DEVICES; i++) {
            VictronDeviceState st;
            if (gwConfig.dev[i].enabled && victronGetState(i, st) && st.keyErrors > 0 && !st.valid)
                debugOutput(String(gwConfig.dev[i].name) + ": " + String(st.keyErrors) + " adverts failed to decrypt - check key", LogLevel::Error);
        }
    }
}

// Start WiFi access point and web server; AP shuts down WIFI_AP_TIMEOUT seconds later
bool StartWifiAP()
{
    debugOutput("Setting WiFi access point ...", LogLevel::Info);
    switch (otaStartWifi()) {
    case 0:
        debugOutput("Established WiFi access point", LogLevel::Info);
        debugOutput("mDNS responder started. Hostname: " + String(WIFI_HOST), LogLevel::Info);
        break;
    case 1:
        debugOutput("Error setting up WiFi access point", LogLevel::Error);
        return false;
    case 2:
        debugOutput("Error setting up mDNS responder.", LogLevel::Error);
    }

    myWebServer.begin();
    OtaWifiAPUP = true;
    victronScanSetWifiActive(true);

    // set timeout and start time for OTA update time limit
    timeout = WIFI_AP_TIMEOUT; // time limit for WiFi AP shutdown in seconds
    startTime = millis();
    return true;
}

void CheckWifiAPTimeout()
{
    if (!OtaWifiAPUP) return;

    loopTime = (millis() - startTime) / 1000;
    if (loopTime > timeout && WiFi.softAPgetStationNum() == 0) {
        // stop OTA Wifi access point 5 minutes after start, if no client is connected anymore; we don't want to run the AP forever
        otaStopWifi();
        OtaWifiAPUP = false;
        victronScanSetWifiActive(false);
        debugOutput("Shutdown OTA WiFi access point.", LogLevel::Info);
    }
}

// Long press of the Atom button (re-)opens the WiFi access point for another WIFI_AP_TIMEOUT seconds
void CheckButton()
{
    static uint32_t pressedSince = 0;
    static bool handled = false;

    if (digitalRead(BUTTON_PIN) == LOW) {
        if (pressedSince == 0) pressedSince = millis();
        if (!handled && millis() - pressedSince >= BUTTON_LONG_PRESS_MS) {
            handled = true;
            neopixelWrite(LED_PIN, 20, 20, 20); // white flash: button accepted
            if (OtaWifiAPUP) {
                startTime = millis(); // extend running AP
                debugOutput("Button: WiFi access point timeout extended.", LogLevel::Info);
            } else {
                debugOutput("Button: starting WiFi access point.", LogLevel::Info);
                StartWifiAP();
            }
        }
    } else {
        pressedSince = 0;
        handled = false;
    }
}

// Status LED: green = all enabled devices deliver data, yellow = some, red = none; blinks blue while WiFi AP is up
void UpdateStatusLed()
{
    static uint32_t lastUpdate = 0;
    static bool blinkPhase = false;

    if (millis() - lastUpdate < 500) return;

    lastUpdate = millis();
    blinkPhase = !blinkPhase;

    if (OtaWifiAPUP && blinkPhase) {
        neopixelWrite(LED_PIN, 0, 0, 20);
        return;
    }

    int enabled = 0, fresh = 0;
    for (int i = 0; i < GW_MAX_DEVICES; i++) {
        if (!gwConfig.dev[i].enabled) continue;
        enabled++;
        if (deviceFresh[i]) fresh++;
    }
    if (enabled > 0 && fresh == enabled)
        neopixelWrite(LED_PIN, 0, 20, 0);
    else if (fresh > 0)
        neopixelWrite(LED_PIN, 20, 12, 0);
    else
        neopixelWrite(LED_PIN, 20, 0, 0);
}

// Call back for NMEA2000 open. This will be called, when library starts bus communication.
// See NMEA2000.SetOnOpen(OnN2kOpen); in setup()
void OnN2kOpen()
{
    // Start schedulers now.
    for (int i = 0; i < GW_MAX_DEVICES; i++) DeviceScheduler[i].UpdateNextTime();
    BatConfScheduler.UpdateNextTime();
}

void CheckN2kSourceAddressChange()
{
    int SourceAddress = NMEA2000.GetN2kSource();

    if (SourceAddress != NodeAddress) { // Save potentially changed Source Address to NVS memory
        NodeAddress = SourceAddress; // Set new Node Address (to save only once)
        preferences.begin("nvs", false);
        preferences.putInt("LastNodeAddress", SourceAddress);
        preferences.end();
        debugOutput("Address change. New address = " + String(SourceAddress), LogLevel::Info);
    }
}
