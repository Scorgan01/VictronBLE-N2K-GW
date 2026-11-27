// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Ulrich Meine
// Conversion of decoded Victron records to NMEA2000 messages

#ifndef _N2KSENDER_H
#define _N2KSENDER_H

#include "config.h"
#include "victronscan.h"

// PGNs this gateway transmits (for NMEA2000.ExtendTransmitMessages)
extern const unsigned long N2kTransmitMessages[];

// Send all measured-value PGNs for one device; returns false, if a message could not be sent
bool n2kSendDeviceData(const GwDeviceCfg& cfg, const VictronDeviceState& st, unsigned char sid);

// Send static PGN 127513 (battery configuration) for a battery monitor device
bool n2kSendBatteryConfig(const GwDeviceCfg& cfg);

// Send counters per transmitted PGN; "sent" = accepted by the CAN send buffer, "failed" = SendMsg() returned false
typedef struct {
    unsigned long pgn;
    const char* name;
    uint32_t sent;
    uint32_t failed;
} N2kTxStats;
bool n2kGetTxStats(int idx, N2kTxStats& out); // idx 0..; false if no more PGNs

// Log decoded record values (debug output, level 6)
void n2kLogDeviceData(const GwDeviceCfg& cfg, const VictronDeviceState& st);

#endif
