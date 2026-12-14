#include "hardware_manager.h"
#include "database_manager.h"

/*
   IMPORTANT NOTE REGARDING COMMS:
   loop() must run as fast as possible. Never delay() or block in it, or the
   node is "deaf" to the radio for that time.
*/

// --- sensor node ---
#ifdef NODE_TYPE_SENSOR
static const unsigned long ASSIGN_RETRY_MS  = 10000;
static const unsigned long HEARTBEAT_MS     = 60000;
static const unsigned long SEND_RETRY_MS    = 1000;
static const unsigned long DEBOUNCE_MS      = 50;

static unsigned long lastRequest    = 0;
static unsigned long lastReport     = 0; // last status the viewer acknowledged
static unsigned long lastAttempt    = 0; // last status send attempt
static unsigned long lastDoorChange = 0;
static int lastDoorReading          = -1;
static int reportedDoor             = -1; // -1 forces a report as soon as we are assigned

void setup() {
    Serial.begin(115200);
    pinMode(RS_PIN, INPUT_PULLUP);
    setupRadio(UNASSIGNED_ID);
    // TODO: decide what kind of sensor node this is (door, camera)
}

void loop() {
    sensorListen();
    unsigned long now = millis();

    if (nodeID == UNASSIGNED_ID) {
        if (lastRequest == 0 || now - lastRequest >= ASSIGN_RETRY_MS) {
            lastRequest = now;
            Serial.println("Requesting Assignment");
            sendRequestAssignment();
        }
        return;
    }

    // Debounce: trust a door reading only once it has been stable for DEBOUNCE_MS
    int door = digitalRead(RS_PIN);
    if (door != lastDoorReading) {
        lastDoorReading = door;
        lastDoorChange = now;
    }
    bool doorChanged = now - lastDoorChange >= DEBOUNCE_MS && door != reportedDoor;
    bool heartbeatDue = now - lastReport >= HEARTBEAT_MS;

    // Report door changes and a once-a-minute heartbeat; retry failures without blocking
    if ((doorChanged || heartbeatDue) && now - lastAttempt >= SEND_RETRY_MS) {
        lastAttempt = now;
        if (sendStatus(door == HIGH)) {
            reportedDoor = door;
            lastReport = now;
        }
    }
}
#endif

// --- viewing node ---
#ifdef NODE_TYPE_VIEWER
#include "web_server.h"

static const unsigned long SCREEN_REFRESH_MS    = 5000;
static const unsigned long VIEWER_HEARTBEAT_MS  = 60000;

static unsigned long lastScreenUpdate   = 0;
static unsigned long lastHeartBeat      = 0;

void setup() {
    Serial.begin(115200);

    #ifndef WEB_TEST_MODE
        setupScreen();
    #endif

    if (!initDatabase()) {
        Serial.println("An error occurred while mounting LittleFS");
        while (true) delay(1000);
    }
    nodeID = VIEWER_ID;
    updateViewerRecord();

    #ifndef WEB_TEST_MODE
        setupRadio(nodeID);
        // radio runs on core 0 so the web server and screen never make it miss packets
        xTaskCreatePinnedToCore(receiverListen, "ReceiverListenTask", 8192, NULL, 1, NULL, 0);
    #endif

    startNetwork();
}

void loop() {
    unsigned long now = millis();

    #ifndef WEB_TEST_MODE
        if (now - lastScreenUpdate >= SCREEN_REFRESH_MS) {
            lastScreenUpdate = now;
            updateScreen();
        }
    #endif

    if (now - lastHeartBeat >= VIEWER_HEARTBEAT_MS) {
        lastHeartBeat = now;
        updateViewerRecord();
    }

    serviceNetwork();
    serviceDatabase();
}
#endif
