#ifdef NODE_TYPE_VIEWER

#include "web_server.h"
#include "database_manager.h"

#include <WiFi.h>
#include <DNSServer.h>
#include <LittleFS.h>
#include <Preferences.h>
#include <ESPAsyncWebServer.h>

#define HOST_NAME           "range-sentinel.com"
#define AP_SSID             "Range-Sentinel-Gateway"
#define DEFAULT_PASSWORD    "password"
#define PASSWORD_KEY        "wifi_pass"
#define DNS_PORT            53
#define HTTP_PORT           80
#define AP_RESTART_DELAY_MS 1000 // lets the HTTP response reach the phone before the AP restarts

static AsyncWebServer server(HTTP_PORT);
static DNSServer dnsServer;
static Preferences prefs;

// A password change is applied from loop() shortly after the request, not inside the handler.
static char pendingPassword[64];
static volatile bool passwordPending = false;
static unsigned long passwordRequestedAt = 0;

// The DNS server answers every name with our IP, so send other host names to the canonical one.
static AsyncMiddlewareFunction ensureHost([](AsyncWebServerRequest* request, ArMiddlewareNext next) {
    if (request->host() == HOST_NAME) {
        next();
    } else {
        request->redirect("http://" HOST_NAME);
    }
});

static void sendJson(AsyncWebServerRequest* request, const String& json) {
    request->send(200, "application/json", json);
}

// Returns the "id" query parameter as a node ID, or sends a 400 and returns 0.
static uint8_t requireNodeId(AsyncWebServerRequest* request) {
    const AsyncWebParameter* param = request->getParam("id");
    String id = param ? param->value() : String();
    id.trim();
    bool valid = id.length() > 0 && id.length() <= 3;
    for (size_t i = 0; valid && i < id.length(); i++) valid = isDigit(id[i]);
    long value = valid ? id.toInt() : 0;
    if (value < 1 || value > 255) {
        request->send(400, "text/plain", "Error: id must be an integer from 1 to 255");
        return 0;
    }
    return (uint8_t)value;
}

static void sendNodeResult(AsyncWebServerRequest* request, bool found, const char* message) {
    if (found) {
        request->send(200, "text/plain", message);
    } else {
        request->send(404, "text/plain", "Error: Unknown node ID");
    }
}

static void registerRoutes() {
    server.on("/web/nodes", HTTP_GET, [](AsyncWebServerRequest* request) {
        sendJson(request, getDatabaseForWeb());
    });

    server.on("/web/alerts", HTTP_GET, [](AsyncWebServerRequest* request) {
        sendJson(request, getActiveAlertsAsJson());
    });

    server.on("/web/history", HTTP_GET, [](AsyncWebServerRequest* request) {
        sendJson(request, getEventLogAsJson());
    });

    server.on("/web/ack", HTTP_POST, [](AsyncWebServerRequest* request) {
        uint8_t id = requireNodeId(request);
        if (id) sendNodeResult(request, clearAlertLatch(id), "Ok: Latch cleared");
    });

    server.on("/web/rename", HTTP_POST, [](AsyncWebServerRequest* request) {
        uint8_t id = requireNodeId(request);
        if (!id) return;
        const AsyncWebParameter* param = request->getParam("name");
        String name = param ? param->value() : String();
        name.trim();
        if (name.isEmpty()) {
            request->send(400, "text/plain", "Error: Name cannot be empty");
            return;
        }
        sendNodeResult(request, updateNodeName(id, name.c_str()), "Name updated");
    });

    server.on("/web/wifi-password", HTTP_POST, [](AsyncWebServerRequest* request) {
        const AsyncWebParameter* param = request->getParam("password");
        String password = param ? param->value() : String();
        password.trim();
        if (password.length() < 8 || password.length() > 63) { // WPA2 limits
            request->send(400, "text/plain", "Error: WiFi password must be 8 to 63 characters");
            return;
        }
        strlcpy(pendingPassword, password.c_str(), sizeof(pendingPassword));
        passwordRequestedAt = millis();
        passwordPending = true;
        request->send(200, "text/plain", "WiFi password updated");
    });
}

void startNetwork() {
    prefs.begin("rangesentinel", false);
    WiFi.softAP(AP_SSID, prefs.getString(PASSWORD_KEY, DEFAULT_PASSWORD));
    Serial.printf("Access IP Address: %s\n", WiFi.softAPIP().toString().c_str());

    dnsServer.start(DNS_PORT, "*", WiFi.softAPIP());

    server.addMiddleware(&ensureHost);
    registerRoutes();
    server.serveStatic("/", LittleFS, "/www/").setDefaultFile("index.html");
    server.begin();
}

void serviceNetwork() {
    dnsServer.processNextRequest();

    if (passwordPending && millis() - passwordRequestedAt >= AP_RESTART_DELAY_MS) {
        passwordPending = false;
        prefs.putString(PASSWORD_KEY, pendingPassword);
        if (!WiFi.softAP(AP_SSID, pendingPassword)) Serial.println("Could not update WiFi password");
    }
}

#endif
