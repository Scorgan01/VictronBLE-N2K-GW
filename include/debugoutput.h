// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Ulrich Meine
// Library for debug output to Serial

#ifndef _DEBUGOUTPUT_H
#define _DEBUGOUTPUT_H

#include <Arduino.h>
#include <WString.h>

// Log levels: a message is written, if its level is <= MIN_LOG_LEVEL
enum class LogLevel : uint8_t {
    Off = 0,
    Fatal = 1,
    Error = 2,
    Warn = 3,
    Info = 4,
    Debug = 5,
    Trace = 6,
    All = 7
};

constexpr LogLevel MIN_LOG_LEVEL = LogLevel::Info; // default log level, until set from the configuration (web page)
extern HardwareSerial Serial;

const char* logLevelName(LogLevel logLevel);
void setLogLevel(LogLevel logLevel); // active log level: messages with a higher level are dropped
bool logLevelActive(LogLevel logLevel); // true, if messages of this level are written (skip building expensive texts)

void debugOutput(String text, LogLevel logLevel = LogLevel::Info);

#endif
