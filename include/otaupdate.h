// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Ulrich Meine
// Library for web page definition for OTA code update

#ifndef _OTAUPDATE_H
#define _OTAUPDATE_H

#include <ESPmDNS.h>
#include <Update.h>
#include <WiFi.h>
#include <WiFiAP.h>
#include <AsyncTCP.h>
#include <ESPAsyncWebServer.h>

#if __has_include("WiFiSecrets.h")
#include "WiFiSecrets.h" // Passwords saved in this file to be hidden from version control and sharing
#else
#error "include/WiFiSecrets.h is missing: copy include/WiFiSecrets.h.example to include/WiFiSecrets.h and set your passwords"
#endif
#include "debugoutput.h"

// Web page login (HTTP Basic Auth). Define both in WiFiSecrets.h to override the defaults.
#ifndef SECRET_WEB_USER
#define SECRET_WEB_USER "admin"
#endif
#ifndef SECRET_WEB_PASSWORD
#define SECRET_WEB_PASSWORD SECRET_WIFI_PASSWORD // default: same as WiFi AP password
#endif

const IPAddress AP_IPADDRESS(192, 168, 21, 1); // Wifi access point server ip address
const IPAddress AP_GATEWAY(192, 168, 21, 1); // Wifi access point server gateway
const IPAddress AP_SUBNET(255, 255, 255, 0); // Wifi access point server subnet
static const char* WIFI_HOST = "victrongw"; // hostname "victrongw.local"
static const char* WEB_REALM = "VictronGW";
static const int WEBSERVER_PORT = 80;
extern AsyncWebServer myWebServer;
extern AsyncWebSocket myLogWebSocket;

// Setup WiFi access point with SSID and password
int otaStartWifi(); // 0 = success; 1 = access point not established; 2 = mDNS responder not established
void otaStopWifi(); // stop web server, mDNS and WiFi
void onWsEvent(AsyncWebSocket * server, AsyncWebSocketClient * client, AwsEventType type, void * arg, uint8_t *data, size_t len);
// Define OTA web server with code update function
void otaDefineOTAWebSite();
void otaDefineOTAWebPages(String& pg_update); // Define OTA update page

// HTTP Basic Auth check; sends the 401 challenge and returns false, if not authenticated
bool webCheckAuth(AsyncWebServerRequest* request);

// Deferred restart (lets the web response go out before rebooting); handled by otaHandleRestart() in loop()
void webRequestRestart(uint32_t delayMs = 1000);
void otaHandleRestart();

#endif
