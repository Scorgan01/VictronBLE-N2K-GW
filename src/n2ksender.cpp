// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Ulrich Meine
// Conversion of decoded Victron records to NMEA2000 messages
// Uses the NMEA2000 library of Timo Lappalainen: https://github.com/ttlappalainen
// Scorgan - Ulrich Meine
//
// Mapping per Victron device type:
//   Battery monitor (SmartShunt, BMV): 127508 battery status (V, I, temperature)
//                                      127506 DC detailed status (SOC, SOH, time remaining, capacity)
//                                      127508 starter battery (aux instance), if aux input = starter voltage
//                                      127513 battery configuration (static, sent by n2kSendBatteryConfig)
//   Solar charger (MPPT):              127507 charger status, 127508 charger output (own instance)
//   DC-DC converter (Orion):           127507 charger status, 127508 converter output (own instance)
//   AC charger (Blue Smart):           127507 charger status, 127508 per output (instance, +1, +2)
//   Inverter (Phoenix, Multi RS, VE.Bus): 127750 converter status, 127508 battery side (own instance)

#include "n2ksender.h"

#include <N2kMessages.h>
#include <NMEA2000.h>
#include <math.h>

#include "debugoutput.h"

extern tNMEA2000& NMEA2000; // created in main.cpp by NMEA2000_CAN.h

const unsigned long N2kTransmitMessages[] PROGMEM = {
    127506L, // DC detailed status
    127507L, // charger status
    127508L, // battery status
    127513L, // battery configuration status
    127750L, // converter status
    0
};

// send counters per PGN (index as in N2kTransmitMessages); written in loop(), read by the web page task
// (aligned 32 bit values: reads are atomic, no lock needed)
static const int N2K_TX_PGN_COUNT = sizeof(N2kTransmitMessages) / sizeof(N2kTransmitMessages[0]) - 1;
static volatile uint32_t txOk[N2K_TX_PGN_COUNT];
static volatile uint32_t txFailed[N2K_TX_PGN_COUNT];

static void countSend(unsigned long pgn, bool ok)
{
    for (int i = 0; i < N2K_TX_PGN_COUNT; i++) {
        if (N2kTransmitMessages[i] == pgn) {
            if (ok) txOk[i]++; else txFailed[i]++;
            return;
        }
    }
}

bool n2kGetTxStats(int idx, N2kTxStats& out)
{
    static const char* const names[N2K_TX_PGN_COUNT] = { "DC detailed status", "Charger status", "Battery status",
        "Battery configuration", "Converter status" };
    if (idx < 0 || idx >= N2K_TX_PGN_COUNT) return false;
    out.pgn = N2kTransmitMessages[idx];
    out.name = names[idx];
    out.sent = txOk[idx];
    out.failed = txFailed[idx];
    return true;
}

// NAN-safe conversions to N2k "not available"
static inline double n2kD(float v) { return isnan(v) ? N2kDoubleNA : (double)v; }
static inline double n2kTempK(float c) { return isnan(c) ? N2kDoubleNA : CToKelvin((double)c); }

static String fmt(float v, int decimals, const char* unit)
{
    if (isnan(v)) return "n/a";
    return String(v, decimals) + " " + unit;
}

// trace log of a sent message, similar to the BLE record log
static void traceSent(const tN2kMsg& msg, const String& text)
{
    debugOutput("N2k PGN " + String(msg.PGN) + " sent: " + text, LogLevel::Trace);
}

static bool sendMsg(tN2kMsg& msg)
{
    if (NMEA2000.SendMsg(msg)) {
        countSend(msg.PGN, true);
        return true;
    }
    countSend(msg.PGN, false);
    debugOutput("Error sending N2k PGN " + String(msg.PGN), LogLevel::Warn);
    return false;
}

// Victron charger state (VE.Direct "CS") -> N2k charge state
static tN2kChargeState victronToN2kChargeState(uint8_t state)
{
    switch (state) {
    case VICTRONBLE_STATE_OFF:
    case VICTRONBLE_STATE_LOW_POWER:
        return N2kCS_Not_Charging;
    case VICTRONBLE_STATE_FAULT:
        return N2kCS_Fault;
    case VICTRONBLE_STATE_BULK:
        return N2kCS_Bulk;
    case VICTRONBLE_STATE_ABSORPTION:
        return N2kCS_Absorption;
    case VICTRONBLE_STATE_FLOAT:
    case VICTRONBLE_STATE_STORAGE:
        return N2kCS_Float;
    case VICTRONBLE_STATE_EQUALIZE:
        return N2kCS_Equalise;
    case VICTRONBLE_STATE_POWER_SUPPLY:
        return N2kCS_Constant_VI;
    default:
        return N2kCS_Unavailable;
    }
}

// Victron inverter/VE.Bus device state -> N2k converter mode (same numbering, see tN2kConvMode)
static tN2kConvMode victronToN2kConvMode(uint8_t state)
{
    if (state <= 11) return (tN2kConvMode)state;
    if (state == VICTRONBLE_STATE_EXTERNAL_CONTROL) return N2kCICS_Hub1;
    return N2kCICS_NotAvailable;
}

static bool sendChargerStatus(const GwDeviceCfg& cfg, uint8_t state)
{
    tN2kMsg msg;
    SetN2kPGN127507(msg, cfg.instance, cfg.auxInstance, victronToN2kChargeState(state), N2kCM_Standalone,
        state == VICTRONBLE_STATE_OFF ? N2kOnOff_Off : N2kOnOff_On, N2kOnOff_Unavailable, N2kDoubleNA);
    bool ok = sendMsg(msg);
    if (ok && logLevelActive(LogLevel::Trace))
        traceSent(msg, "inst " + String(cfg.instance) + ", battery " + String(cfg.auxInstance) + ", "
                + victronble_state_str(state) + " -> charge state " + String((int)victronToN2kChargeState(state)));
    return ok;
}

static bool sendBatteryStatus(unsigned char instance, float voltage, float current, float tempC, unsigned char sid)
{
    tN2kMsg msg;
    if (isnan(voltage)) return true; // nothing to report
    SetN2kPGN127508(msg, instance, n2kD(voltage), n2kD(current), n2kTempK(tempC), sid);
    bool ok = sendMsg(msg);
    if (ok && logLevelActive(LogLevel::Trace))
        traceSent(msg, "inst " + String(instance) + ", " + fmt(voltage, 2, "V") + ", " + fmt(current, 3, "A") + ", temp "
                + fmt(tempC, 1, "C") + ", SID " + String(sid));
    return ok;
}

static bool sendBatteryMonitor(const GwDeviceCfg& cfg, const victronble_battery_monitor_t& b, unsigned char sid)
{
    tN2kMsg msg;
    bool ok = true;

    // PGN 127506 - DC detailed status
    unsigned char soc = isnan(b.soc) ? N2kUInt8NA : (unsigned char)constrain(lroundf(b.soc), 0, 100);
    unsigned char soh = cfg.stateOfHealth <= 100 ? cfg.stateOfHealth : N2kUInt8NA;
    double timeRemaining = (b.remaining_minutes == VICTRONBLE_TTG_NA) ? N2kDoubleNA : (double)b.remaining_minutes * 60.0; // seconds
    double capacity = cfg.capacityAh > 0 ? AhToCoulomb((double)cfg.capacityAh) : N2kDoubleNA;
    SetN2kPGN127506(msg, sid, cfg.instance, N2kDCt_Battery, soc, soh, timeRemaining, N2kDoubleNA, capacity);
    bool sent = sendMsg(msg);
    if (sent && logLevelActive(LogLevel::Trace))
        traceSent(msg, "inst " + String(cfg.instance) + ", SOC " + (soc == N2kUInt8NA ? String("n/a") : String(soc) + " %")
                + ", SOH " + (soh == N2kUInt8NA ? String("n/a") : String(soh) + " %") + ", TTG "
                + (b.remaining_minutes == VICTRONBLE_TTG_NA ? String("n/a") : String((long)timeRemaining) + " s")
                + ", capacity " + fmt(cfg.capacityAh > 0 ? cfg.capacityAh : NAN, 0, "Ah") + ", SID " + String(sid));
    ok &= sent;

    // PGN 127508 - battery status (house battery)
    ok &= sendBatteryStatus(cfg.instance, b.voltage, b.current, b.temperature, sid);

    // PGN 127508 - starter battery, if the aux input measures the starter battery voltage
    if (b.aux_mode == 0 && !isnan(b.aux_voltage)) {
        ok &= sendBatteryStatus(cfg.auxInstance, b.aux_voltage, NAN, NAN, sid);
    }
    return ok;
}

static bool sendInverter(const GwDeviceCfg& cfg, const victronble_inverter_t& inv, unsigned char sid)
{
    tN2kMsg msg;
    bool ok = true;

    SetN2kPGN127750(msg, sid, cfg.instance, victronToN2kConvMode(inv.state),
        (inv.alarms & 0x04) ? N2kTS_Warning : N2kTS_OK, // high temperature
        (inv.alarms & 0x08) ? N2kOS_Overload : N2kOS_OK, // overload
        (inv.alarms & 0x01) ? N2kDCVS_Warning : N2kDCVS_OK, // low DC voltage
        N2kRP_NotAvailable);
    bool sent = sendMsg(msg);
    if (sent && logLevelActive(LogLevel::Trace))
        traceSent(msg, "inst " + String(cfg.instance) + ", mode " + String((int)victronToN2kConvMode(inv.state)) + ", alarms 0x"
                + String(inv.alarms, HEX) + ", SID " + String(sid));
    ok &= sent;
    ok &= sendBatteryStatus(cfg.instance, inv.battery_voltage, inv.battery_current, NAN, sid);
    return ok;
}

bool n2kSendDeviceData(const GwDeviceCfg& cfg, const VictronDeviceState& st, unsigned char sid)
{
    const victronble_record_t& r = st.rec;
    bool ok = true;

    switch (r.type) {
    case VICTRONBLE_DEV_BATTERY_MONITOR:
        ok = sendBatteryMonitor(cfg, r.u.batmon, sid);
        break;

    case VICTRONBLE_DEV_SOLAR_CHARGER:
        ok &= sendChargerStatus(cfg, r.u.solar.state);
        ok &= sendBatteryStatus(cfg.instance, r.u.solar.battery_voltage, r.u.solar.battery_current, NAN, sid);
        break;

    case VICTRONBLE_DEV_DCDC_CONVERTER:
        ok &= sendChargerStatus(cfg, r.u.dcdc.state);
        ok &= sendBatteryStatus(cfg.instance, r.u.dcdc.output_voltage, r.u.dcdc.output_current, NAN, sid);
        break;

    case VICTRONBLE_DEV_AC_CHARGER:
        ok &= sendChargerStatus(cfg, r.u.ac.state);
        ok &= sendBatteryStatus(cfg.instance, r.u.ac.voltage1, r.u.ac.current1, r.u.ac.temperature, sid);
        ok &= sendBatteryStatus(cfg.instance + 1, r.u.ac.voltage2, r.u.ac.current2, NAN, sid); // skipped if absent (NAN)
        ok &= sendBatteryStatus(cfg.instance + 2, r.u.ac.voltage3, r.u.ac.current3, NAN, sid);
        break;

    case VICTRONBLE_DEV_INVERTER:
        ok = sendInverter(cfg, r.u.inverter, sid);
        break;

    default:
        break; // no decoder in victronble -> nothing to send
    }
    return ok;
}

bool n2kSendBatteryConfig(const GwDeviceCfg& cfg)
{
    tN2kMsg msg;
    double capacity = cfg.capacityAh > 0 ? AhToCoulomb((double)cfg.capacityAh) : N2kDoubleNA;

    SetN2kPGN127513(msg, cfg.instance, (tN2kBatType)cfg.batType, N2kDCES_Unavailable,
        (tN2kBatNomVolt)cfg.nominalVoltage, (tN2kBatChem)cfg.batChemistry, capacity,
        cfg.tempCoefficient, cfg.peukertExponent, cfg.chargeEfficiency);
    bool ok = sendMsg(msg);
    if (ok && logLevelActive(LogLevel::Trace))
        traceSent(msg, "inst " + String(cfg.instance) + ", capacity " + fmt(cfg.capacityAh > 0 ? cfg.capacityAh : NAN, 0, "Ah")
                + ", type " + String(cfg.batType) + ", chemistry " + String(cfg.batChemistry) + ", nominal "
                + String(configNomVoltToVolts(cfg.nominalVoltage)) + " V, Peukert " + String(cfg.peukertExponent, 2)
                + ", efficiency " + String(cfg.chargeEfficiency) + " %, temp. coeff. " + String(cfg.tempCoefficient) + " %");
    return ok;
}

void n2kLogDeviceData(const GwDeviceCfg& cfg, const VictronDeviceState& st)
{
    if (!logLevelActive(LogLevel::Trace)) return; // all messages below are Trace: don't build the texts
    const victronble_record_t& r = st.rec;
    String head = String(cfg.name) + " (" + victronble_device_type_str(r.type) + ", RSSI " + String(st.rssi) + " dBm): ";

    switch (r.type) {
    case VICTRONBLE_DEV_BATTERY_MONITOR: {
        const victronble_battery_monitor_t& b = r.u.batmon;
        String aux;
        switch (b.aux_mode) {
        case 0: aux = "starter " + fmt(b.aux_voltage, 2, "V"); break;
        case 1: aux = "midpoint (not decoded)"; break;
        case 2: aux = "temp " + fmt(b.temperature, 1, "C"); break;
        default: aux = "none";
        }
        debugOutput(head + fmt(b.voltage, 2, "V") + ", " + fmt(b.current, 3, "A") + ", SOC " + fmt(b.soc, 1, "%")
                + ", consumed " + fmt(b.consumed_ah, 1, "Ah") + ", TTG "
                + (b.remaining_minutes == VICTRONBLE_TTG_NA ? String("n/a") : String(b.remaining_minutes) + " min")
                + ", aux " + aux + ", alarm 0x" + String(b.alarm, HEX),
            LogLevel::Trace);
        break;
    }
    case VICTRONBLE_DEV_SOLAR_CHARGER:
        debugOutput(head + victronble_state_str(r.u.solar.state) + ", err " + String(r.u.solar.error) + ", "
                + fmt(r.u.solar.battery_voltage, 2, "V") + ", " + fmt(r.u.solar.battery_current, 1, "A") + ", PV "
                + fmt(r.u.solar.pv_power, 0, "W") + ", yield " + String(r.u.solar.yield_today_wh) + " Wh, load "
                + fmt(r.u.solar.load_current, 1, "A"),
            LogLevel::Trace);
        break;
    case VICTRONBLE_DEV_DCDC_CONVERTER:
        debugOutput(head + victronble_state_str(r.u.dcdc.state) + ", err " + String(r.u.dcdc.error) + ", in "
                + fmt(r.u.dcdc.input_voltage, 2, "V") + ", out " + fmt(r.u.dcdc.output_voltage, 2, "V") + " "
                + fmt(r.u.dcdc.output_current, 2, "A"),
            LogLevel::Trace);
        break;
    case VICTRONBLE_DEV_AC_CHARGER:
        debugOutput(head + victronble_state_str(r.u.ac.state) + ", err " + String(r.u.ac.error) + ", out1 "
                + fmt(r.u.ac.voltage1, 2, "V") + " " + fmt(r.u.ac.current1, 1, "A") + ", out2 "
                + fmt(r.u.ac.voltage2, 2, "V") + ", out3 " + fmt(r.u.ac.voltage3, 2, "V") + ", temp "
                + fmt(r.u.ac.temperature, 0, "C") + ", AC " + fmt(r.u.ac.ac_current, 1, "A"),
            LogLevel::Trace);
        break;
    case VICTRONBLE_DEV_INVERTER:
        debugOutput(head + "state " + String(r.u.inverter.state) + ", alarms 0x" + String(r.u.inverter.alarms, HEX)
                + ", " + fmt(r.u.inverter.battery_voltage, 2, "V") + ", " + fmt(r.u.inverter.battery_current, 1, "A")
                + ", AC " + fmt(r.u.inverter.ac_power, 0, "W"),
            LogLevel::Trace);
        break;
    default:
        debugOutput(head + "record type 0x" + String(st.recordType, HEX) + " not supported by victronble", LogLevel::Trace);
    }
}
