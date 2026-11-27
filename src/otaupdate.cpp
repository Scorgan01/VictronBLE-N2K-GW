// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Ulrich Meine
// Library for web page definition for OTA code update
// Scorgan - Ulrich Meine

#include "otaupdate.h"

#include "webconfig.h" // common page layout

// body of the firmware update page (head and menu: webBeginPage())
static const char UPDATE_BODY[] PROGMEM =
    "<table class='kv'><tr><th>Current firmware</th><td>" FW_VERSION "</td></tr></table>"
    "<fieldset class='dev up'><legend>Upload new firmware</legend>"
    "<form method='POST' action='#' enctype='multipart/form-data' id='upload-form'>"
    "<p><input type='file' name='update' accept='.bin'></p>"
    "<p><input type='submit' value='Upload and update'></p>"
    "</form>"
    "<div class='bar'><div id='prg'>0%</div></div>"
    "<p id='msg'></p>"
    "</fieldset>"
    "<script>"
    "var prg=document.getElementById('prg'),msg=document.getElementById('msg'),form=document.getElementById('upload-form');"
    "function done(t,ok){msg.textContent=t;msg.className=ok?'ok':'bad';}"
    "form.addEventListener('submit',function(e){"
    "e.preventDefault();"
    "if(!form.update.files.length){done('Please select a firmware file (.bin) first.',false);return;}"
    "var req=new XMLHttpRequest();"
    "req.open('POST','/update');"
    "req.upload.addEventListener('progress',function(p){"
    "if(p.lengthComputable){var w=Math.round(p.loaded/p.total*100)+'%';prg.textContent=w;prg.style.width=w;"
    "if(w==='100%')prg.style.backgroundColor='#04AA6D';}"
    "});"
    "req.onload=function(){if(req.responseText==='OK'){done('Update done - gateway restarts, status page loads in 15 s.',true);"
    "setTimeout(function(){location='/';},15000);}else done('Update FAILED',false);};"
    "req.onerror=function(){done('Upload FAILED - connection lost',false);};"
    "msg.textContent='Uploading ...';msg.className='';"
    "req.send(new FormData(form));"
    "});"
    "</script></body></html>";

// body of the log page: live debug messages via WebSocket /log
static const char LOG_BODY[] PROGMEM =
    "<div id='log'></div>"
    "<script>"
    "var log=document.getElementById('log');"
    "function add(t){var end=log.scrollTop+log.clientHeight>=log.scrollHeight-20;"
    "var d=document.createElement('div');d.textContent=t;log.appendChild(d);if(end)log.scrollTop=log.scrollHeight;}"
    "var socket=new WebSocket('ws://'+window.location.host+'/log');"
    "socket.onmessage=function(event){add(event.data);};"
    "socket.onclose=function(){add('--- connection closed, reload page to reconnect ---');};"
    "</script></body></html>";

AsyncWebServer myWebServer(WEBSERVER_PORT);
AsyncWebSocket myLogWebSocket("/log");

static volatile bool restartRequested = false;
static uint32_t restartAt = 0;

// Setup WiFi access point with SSID and password
int otaStartWifi()
{
    int errorCode = 0;

    debugOutput("Setting WiFi access point ...", LogLevel::Trace);
    WiFi.mode(WIFI_AP);
    WiFi.softAPConfig(AP_IPADDRESS, AP_GATEWAY, AP_SUBNET);
    if (!WiFi.softAP(SECRET_WIFI_SSID, SECRET_WIFI_PASSWORD)) {
        errorCode = 1; // error access point setup
    }

    debugOutput("Access point: " + String(SECRET_WIFI_SSID), LogLevel::Info);
    IPAddress IP = WiFi.softAPIP();
    debugOutput("AP IP address: " + IP.toString(), LogLevel::Info);

    if (!MDNS.begin(WIFI_HOST)) { // use mdns for host name resolution
        errorCode = 2; // error mDNS responder setup
    } else {
        MDNS.addService("http", "tcp", WEBSERVER_PORT);
    }

    return errorCode; // 0 = success; 1 = access point not established; 2 = mDNS responder not established
}

void otaStopWifi()
{
    myLogWebSocket.closeAll();
    myWebServer.end();
    MDNS.end();
    WiFi.softAPdisconnect(true);
    WiFi.mode(WIFI_OFF);
}

bool webCheckAuth(AsyncWebServerRequest* request)
{
    if (request->authenticate(SECRET_WEB_USER, SECRET_WEB_PASSWORD)) return true;
    request->requestAuthentication(AsyncAuthType::AUTH_BASIC, WEB_REALM);
    return false;
}

void webRequestRestart(uint32_t delayMs)
{
    restartAt = millis() + delayMs;
    restartRequested = true;
}

void otaHandleRestart()
{
    if (restartRequested && (int32_t)(millis() - restartAt) >= 0) {
        debugOutput("Restarting ...", LogLevel::Info);
        delay(100);
        ESP.restart();
    }
}

// Web socket event handler
void onWsEvent(AsyncWebSocket* server, AsyncWebSocketClient* client, AwsEventType type, void* arg, uint8_t* data, size_t len)
{
    if (type == WS_EVT_CONNECT) {
        debugOutput("Web client connected.", LogLevel::Trace);
    } else if (type == WS_EVT_DISCONNECT) {
        debugOutput("Web client disconnected.", LogLevel::Trace);
    }
}

void otaDefineOTAWebSite() // Define OTA web pages with code update function
{
    myWebServer.on("/update", HTTP_GET, [](AsyncWebServerRequest* request) {
        if (!webCheckAuth(request)) return;
        AsyncResponseStream* r = request->beginResponseStream("text/html", 4096); // whole page fits: no buffer regrowth
        webBeginPage(r, "Firmware update", WebPage::Update);
        r->print(FPSTR(UPDATE_BODY));
        request->send(r);
    });

    myWebServer.on("/update", HTTP_POST, [](AsyncWebServerRequest* request) {
    if (!webCheckAuth(request)) return;
    bool failed = Update.hasError();
    AsyncWebServerResponse *response = request->beginResponse(200, "text/plain", failed ? "FAIL" : "OK");
    response->addHeader("Connection", "close");
    request->send(response);
    if (!failed) webRequestRestart(); }, [](AsyncWebServerRequest* request, String filename, size_t index, uint8_t* data, size_t len, bool final) {
    // upload chunks arrive before the request handler above runs -> check credentials here, too
    if (!request->authenticate(SECRET_WEB_USER, SECRET_WEB_PASSWORD)) return;
    if (!index){
      debugOutput("Update start: " + filename, LogLevel::Info);
      if (!Update.begin(UPDATE_SIZE_UNKNOWN)) {
        debugOutput("Update error.", LogLevel::Info);
        Update.printError(Serial);
      }
    }
    if (Update.write(data, len) != len) {
      debugOutput("Update error.", LogLevel::Info);
      Update.printError(Serial);
    }
    if (final) {
      if (Update.end(true)) {
        debugOutput("Update success: " + String(index+len), LogLevel::Info);
      } else {
        debugOutput("Update error.", LogLevel::Info);
        Update.printError(Serial);
      }
    } });

    myWebServer.on("/log", HTTP_GET, [](AsyncWebServerRequest* request) {
        if (!webCheckAuth(request)) return;
        AsyncResponseStream* r = request->beginResponseStream("text/html", 4096); // whole page fits: no buffer regrowth
        webBeginPage(r, "Log", WebPage::Log);
        r->print(FPSTR(LOG_BODY));
        request->send(r);
    });
}
