#include "hardware_manager.h"
#include "database_manager.h"

#include <WiFi.h>
#include <Wire.h>             // I2C for the screen
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#include <SPI.h>              // bus to the SX1276 LoRa chip
#include <RH_RF95.h>          // physical layer driver (SX1276)
#include <RHMesh.h>           // network layer (routing/mesh)

#define SCREEN_WIDTH        128
#define SCREEN_HEIGHT       64
#define SCREEN_BRIGHTNESS   255 // 0 is darkest, 255 is brightest
#define SEND_ATTEMPTS       3

uint8_t nodeID = UNASSIGNED_ID;

static RH_RF95 rf95(RFM95_CS, RFM95_INT);
static RHMesh manager(rf95, UNASSIGNED_ID);
static uint32_t messagesSent = 0;
static Adafruit_SSD1306 display(SCREEN_WIDTH, SCREEN_HEIGHT, &Wire, OLED_RESET);

// --- SCREEN ---
void setupScreen() {
    Wire.begin(OLED_SDA, OLED_SCL);
    if (!display.begin(SSD1306_SWITCHCAPVCC, 0x3C)) {
        Serial.println(F("OLED failed to initialize"));
        while (true) delay(1000);
    }
    display.ssd1306_command(SSD1306_SETCONTRAST);
    display.ssd1306_command(SCREEN_BRIGHTNESS);

    display.clearDisplay();
    display.setTextColor(SSD1306_WHITE);

    // Centered text: each character is 6px wide per text size unit
    display.setTextSize(1);
    display.setCursor(22, 10);
    display.println(F("RANGE SENTINEL"));

    display.setTextSize(2);
    display.setCursor(28, 25);
    display.println(F("VIEWER"));

    display.drawFastHLine(34, 45, 60, SSD1306_WHITE);

    display.setTextSize(1);
    display.setCursor(22, 52);
    display.print(F("SYSTEM BOOTING"));

    display.display();
}

void updateScreen() {
    float voltage = getBatteryVoltage();
    int pct = batteryPercent(voltage);

    display.clearDisplay();
    display.setTextColor(SSD1306_WHITE);

    // --- HEADER: title + number of phones connected to the access point ---
    display.setTextSize(1);
    display.setCursor(0, 0);
    display.print("RANGE SENTINEL");
    display.drawCircle(115, 2, 2, SSD1306_WHITE);
    display.drawRect(112, 5, 7, 2, SSD1306_WHITE);
    display.setCursor(121, 0);
    display.printf("%d", WiFi.softAPgetStationNum());
    display.drawLine(0, 10, 127, 10, SSD1306_WHITE);

    // --- BATTERY PERCENTAGE (centered for 1, 2 or 3 digits) ---
    display.setCursor(22, 18);
    display.print("Internal Power");
    display.setTextSize(3);
    display.setCursor(pct >= 100 ? 28 : pct < 10 ? 46 : 37, 30);
    display.printf("%d%%", pct);

    // --- FOOTER: mesh icon, node count and voltage ---
    display.drawLine(0, 54, 127, 54, SSD1306_WHITE);
    display.drawCircle(2, 60, 1, SSD1306_WHITE);
    display.drawCircle(8, 60, 1, SSD1306_WHITE);
    display.drawCircle(5, 57, 1, SSD1306_WHITE);
    display.drawLine(2, 60, 5, 57, SSD1306_WHITE);
    display.drawLine(8, 60, 5, 57, SSD1306_WHITE);

    display.setTextSize(1);
    display.setCursor(14, 57);
    display.printf("NODES: %u", numNodesInNetwork);
    display.setCursor(98, 57);
    display.printf("%.2fV", voltage);

    display.display();
}

// --- RADIO ---
void setupRadio(uint8_t address) {
    SPI.begin(SPI_SCK, SPI_MISO, SPI_MOSI, SPI_SS);

    // Manual reset of the LoRa radio to ensure a clean state
    pinMode(RFM95_RST, OUTPUT);
    digitalWrite(RFM95_RST, HIGH);
    delay(10);
    digitalWrite(RFM95_RST, LOW);
    delay(10);
    digitalWrite(RFM95_RST, HIGH);
    delay(10);

    if (!manager.init()) {
        Serial.println("Radio init failed!");
        while (true) delay(1000);
    }
    manager.setThisAddress(address);

    // Must come after manager.init(): it re-initializes the driver, resetting these to defaults
    if (!rf95.setFrequency(RADIO_FREQUENCY_MHZ)) Serial.println("setFrequency failed");
    rf95.setTxPower(RADIO_POWER, false); // false = use PA_BOOST (standard for SX1276)
    if (!rf95.setModemConfig(RH_RF95::Bw125Cr45Sf128)) Serial.println("Invalid modem config!");
}

// Stamps, serializes and sends a packet; returns an RH_ROUTER_ERROR_* code.
static uint8_t sendPacket(MeshPacket& packet, uint8_t destination) {
    packet.messageId = messagesSent++;
    uint8_t raw[RH_MESH_MAX_MESSAGE_LEN];
    size_t len = serializePacket(packet, raw, sizeof(raw));
    if (len == 0) return RH_ROUTER_ERROR_INVALID_LENGTH;
    return manager.sendtoWait(raw, len, destination);
}

static void sendAssignment(uint8_t id, const uint8_t* mac) {
    MeshPacket packet = {};
    packet.readingCount = 2;
    packet.readings[0].type = ASSIGNMENT_ID;
    packet.readings[0].payload.asByte = id;
    packet.readings[1].type = ASSIGNMENT_MAC;
    memcpy(packet.readings[1].payload.asMAC, mac, 6);

    Serial.printf("Broadcasting assignment: ID %d to %s\n", id, macToString(mac).c_str());
    for (int attempt = 0; attempt < SEND_ATTEMPTS; attempt++) {
        if (sendPacket(packet, RH_BROADCAST_ADDRESS) == RH_ROUTER_ERROR_NONE) return;
    }
    Serial.println("Assignment broadcast failed");
}

static void handleViewerPacket(const uint8_t* raw, uint8_t len, uint8_t from) {
    MeshPacket packet;
    if (!deserializePacket(raw, len, packet)) {
        Serial.printf("Dropped malformed packet from %d\n", from);
        return;
    }

    if (from == UNASSIGNED_ID) {
        const Reading* request = findReading(packet, REQUEST_TO_ASSIGN);
        if (!request) return;
        uint8_t id = registerNode(request->payload.asMAC, packet);
        if (id) {
            sendAssignment(id, request->payload.asMAC);
        } else {
            Serial.println("Network full; ignoring assignment request");
        }
    } else if (!updateDatabase(packet, from)) {
        // Happens if the viewer lost its database. TODO: tell the node to re-identify
        Serial.printf("Ignoring packet from unknown node %d\n", from);
    }
}

void receiverListen(void* pvParameters) {
    uint8_t raw[RH_MESH_MAX_MESSAGE_LEN];
    while (true) {
        uint8_t len = sizeof(raw);
        uint8_t from;
        // true if addressed to us; otherwise the mesh forwards it to the right node
        if (manager.recvfromAck(raw, &len, &from)) {
            Serial.printf("Message received from %d\n", from);
            handleViewerPacket(raw, len, from);
        }
        vTaskDelay(1); // yield so the idle task can feed the watchdog
    }
}

void sensorListen() {
    uint8_t raw[RH_MESH_MAX_MESSAGE_LEN];
    uint8_t len = sizeof(raw);
    uint8_t from;
    if (!manager.recvfromAck(raw, &len, &from)) return;
    Serial.printf("Message received from %d\n", from);

    // The only message a sensor acts on is its ID assignment from the viewer
    MeshPacket packet;
    if (nodeID != UNASSIGNED_ID || from != VIEWER_ID || !deserializePacket(raw, len, packet)) return;

    const Reading* id = findReading(packet, ASSIGNMENT_ID);
    const Reading* mac = findReading(packet, ASSIGNMENT_MAC);
    uint8_t ownMac[6];
    readOwnMac(ownMac);
    if (!id || !mac || memcmp(mac->payload.asMAC, ownMac, 6) != 0) return; // not for us
    if (id->payload.asByte == 0 || id->payload.asByte == UNASSIGNED_ID) return;

    nodeID = id->payload.asByte;
    manager.setThisAddress(nodeID);
    Serial.printf("Set my ID to: %d\n", nodeID);
}

void sendRequestAssignment() {
    MeshPacket packet = {};
    packet.readingCount = 1;
    packet.readings[0].type = REQUEST_TO_ASSIGN;
    readOwnMac(packet.readings[0].payload.asMAC);

    uint8_t error = sendPacket(packet, RH_BROADCAST_ADDRESS);
    if (error != RH_ROUTER_ERROR_NONE) Serial.printf("Assignment request failed (error %d)\n", error);
}

bool sendStatus(bool doorClosed) {
    MeshPacket packet = {};
    packet.readingCount = 2;
    packet.readings[0].type = BATTERY_SENSOR;
    packet.readings[0].payload.asFloat = getBatteryVoltage();
    packet.readings[1].type = DOOR_SENSOR;
    packet.readings[1].payload.asBool = doorClosed;

    bool ok = sendPacket(packet, VIEWER_ID) == RH_ROUTER_ERROR_NONE;
    Serial.printf("Status message (door %s) %s\n", doorClosed ? "closed" : "open", ok ? "succeeded" : "failed");
    return ok;
}

// --- MISC ---
void readOwnMac(uint8_t* mac) {
    esp_read_mac(mac, ESP_MAC_WIFI_STA);
}

float getBatteryVoltage() {
    // The board's divider halves the battery voltage; analogReadMilliVolts applies the ADC calibration
    return analogReadMilliVolts(BATTERY_PIN) * 2 / 1000.0f;
}
