// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Ulrich Meine
// Library for debug output to Serial

#include "debugoutput.h"
#include "otaupdate.h"

const char* logLevelName(LogLevel logLevel)
{
    switch (logLevel) {
    case LogLevel::Off: return "OFF";
    case LogLevel::Fatal: return "FATAL";
    case LogLevel::Error: return "ERROR";
    case LogLevel::Warn: return "WARN";
    case LogLevel::Info: return "INFO";
    case LogLevel::Debug: return "DEBUG";
    case LogLevel::Trace: return "TRACE";
    case LogLevel::All: return "ALL";
    }
    return "?";
}

static volatile LogLevel activeLogLevel = MIN_LOG_LEVEL; // 1 byte: safe to read from all tasks

void setLogLevel(LogLevel logLevel)
{
    activeLogLevel = logLevel;
}

bool logLevelActive(LogLevel logLevel)
{
    return logLevel <= activeLogLevel;
}

void debugOutput(String text, LogLevel logLevel)
{
    if (logLevel > activeLogLevel || !Serial) return; // build the message only, if it is written

    String logMessage = String("[") + logLevelName(logLevel) + "] " + text;
    Serial.println(logMessage);
    myLogWebSocket.textAll(logMessage);
}
