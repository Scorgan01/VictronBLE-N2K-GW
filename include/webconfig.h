// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Ulrich Meine
// Web pages: status overview (/) and device configuration (/config)

#ifndef _WEBCONFIG_H
#define _WEBCONFIG_H

#include <ESPAsyncWebServer.h>

enum class WebPage { Status, Config, Log, Update, None }; // menu entry to highlight

void webDefineConfigPages(); // register "/" and "/config" on myWebServer

// common page start for all pages: head with style, <title>, <h1> and menu; caller continues with the body
void webBeginPage(Print* r, const char* title, WebPage active, const char* extraHead = "");

#endif
