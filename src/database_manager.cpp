#include "database_manager.h"
#include "hardware_manager.h"

#include <LittleFS.h>
#include <array>

#define DB_FILE             "/db_backup.json"
#define HISTORY_FILE        "/history_backup.json"
#define SAVE_INTERVAL_MS    300000

size_t numNodesInNetwork = 0;

static std::array<NodeRecord, MAX_NODES> networkDatabase = {};  // index = nodeID - 1
static std::array<NodeRecord, MAX_LOG_ENTRIES> eventLog = {};   // circular buffer history
static size_t logHead = 0;                                      // next slot to write
static SemaphoreHandle_t meshMutex = NULL;
static bool needsPersistence = false;      // something changed since the last save
static volatile bool saveRequested = false; // a user edit wants saving without waiting

// Holds meshMutex for the lifetime of the object. The mutex is not recursive: never nest.
struct MeshLock {
    MeshLock() { xSemaphoreTake(meshMutex, portMAX_DELAY); }
    ~MeshLock() { xSemaphoreGive(meshMutex); }
};

// Caller must hold a MeshLock.
static NodeRecord* getNode(uint8_t nodeID) {
    if (nodeID == 0 || nodeID > MAX_NODES) return nullptr;
    NodeRecord& record = networkDatabase[nodeID - 1];
    return record.nodeID == nodeID ? &record : nullptr;
}

// Caller must hold a MeshLock.
static void logEvent(const NodeRecord& record) {
    eventLog[logHead] = record;
    logHead = (logHead + 1) % MAX_LOG_ENTRIES;
    needsPersistence = true;
}

// Caller must hold a MeshLock. Visits log entries oldest first, or newest first.
template <typename Visit>
static void forEachLogEntry(bool newestFirst, Visit visit) {
    for (size_t i = 0; i < MAX_LOG_ENTRIES; i++) {
        size_t offset = newestFirst ? MAX_LOG_ENTRIES - 1 - i : i;
        const NodeRecord& entry = eventLog[(logHead + offset) % MAX_LOG_ENTRIES];
        if (entry.nodeID != 0) visit(entry);
    }
}

static bool evaluateAlert(const Reading& r) {
    switch (r.type) {
        case DOOR_SENSOR:    return !r.payload.asBool; // false = door open
        case MOTION_SENSOR:  return r.payload.asBool;
        case BATTERY_SENSOR: return r.payload.asFloat < BATTERY_THRESHOLD;
        default:             return false;
    }
}

// Builds a JSON document under the lock and serializes it before releasing.
template <typename Fill>
static String buildJson(Fill fill) {
    JsonDocument doc;
    String output;
    MeshLock lock;
    fill(doc);
    serializeJson(doc, output);
    return output;
}

static bool readJsonFile(const char* path, JsonDocument& doc) {
    if (!LittleFS.exists(path)) return false;
    File file = LittleFS.open(path, "r");
    if (!file) return false;
    DeserializationError error = deserializeJson(doc, file);
    if (error) Serial.printf("DB: Could not parse %s (%s)\n", path, error.c_str());
    return !error;
}

static bool writeJsonFile(const char* path, const JsonDocument& doc) {
    File file = LittleFS.open(path, "w");
    if (!file) {
        Serial.printf("DB: Failed to open %s for writing\n", path);
        return false;
    }
    bool ok = serializeJson(doc, file) > 0;
    file.close();
    if (!ok) Serial.printf("DB: Failed to write %s\n", path);
    return ok;
}

bool initDatabase() {
    meshMutex = xSemaphoreCreateMutex();
    if (!LittleFS.begin(true)) return false;

    // Called before any other task touches the database, so no lock is needed here.
    JsonDocument doc;
    if (readJsonFile(DB_FILE, doc)) {
        for (JsonObjectConst obj : doc.as<JsonArrayConst>()) {
            NodeRecord record;
            jsonToNodeRecord(obj, record);
            if (record.nodeID == 0 || record.nodeID > MAX_NODES) continue;
            record.lastSeen = 0; // timestamps from a previous boot are meaningless now
            networkDatabase[record.nodeID - 1] = record;
            numNodesInNetwork = max(numNodesInNetwork, (size_t)record.nodeID);
        }
        Serial.printf("DB: Restored %u nodes\n", numNodesInNetwork);
    }

    doc.clear();
    if (readJsonFile(HISTORY_FILE, doc)) {
        size_t count = 0;
        for (JsonObjectConst obj : doc["data"].as<JsonArrayConst>()) {
            if (count == MAX_LOG_ENTRIES) break;
            jsonToNodeRecord(obj, eventLog[count++]);
        }
        logHead = count % MAX_LOG_ENTRIES;
        Serial.printf("DB: Restored %u history entries\n", count);
    }
    return true;
}

void updateViewerRecord() {
    float voltage = getBatteryVoltage();
    MeshLock lock;
    NodeRecord& viewer = networkDatabase[VIEWER_ID - 1];
    if (viewer.nodeID != VIEWER_ID) { // first boot
        viewer = {};
        viewer.nodeID = VIEWER_ID;
        strlcpy(viewer.nodeName, "Viewing Node", sizeof(viewer.nodeName));
        readOwnMac(viewer.MACAddress);
        numNodesInNetwork = max(numNodesInNetwork, (size_t)VIEWER_ID);
        needsPersistence = true;
    }
    viewer.lastSeen = millis();
    viewer.lastPacket.readingCount = 1;
    viewer.lastPacket.readings[0] = {};
    viewer.lastPacket.readings[0].type = BATTERY_SENSOR;
    viewer.lastPacket.readings[0].payload.asFloat = voltage;
}

uint8_t registerNode(const uint8_t* mac, const MeshPacket& request) {
    MeshLock lock;
    for (const NodeRecord& record : networkDatabase) {
        if (record.nodeID != 0 && memcmp(record.MACAddress, mac, 6) == 0) {
            Serial.printf("DB: Known MAC, re-assigning ID %d\n", record.nodeID);
            return record.nodeID;
        }
    }
    if (numNodesInNetwork >= MAX_NODES) return 0;

    // TODO: let the user accept new nodes instead of adding them automatically
    NodeRecord& node = networkDatabase[numNodesInNetwork]; // slot for ID numNodesInNetwork + 1
    node = {};
    node.nodeID = ++numNodesInNetwork;
    memcpy(node.MACAddress, mac, 6);
    node.lastPacket = request;
    node.lastSeen = millis();
    snprintf(node.nodeName, sizeof(node.nodeName), "Node %d", node.nodeID);
    logEvent(node);
    Serial.printf("DB: Added node %d\n", node.nodeID);
    return node.nodeID;
}

bool updateDatabase(MeshPacket packet, uint8_t nodeID) {
    MeshLock lock;
    NodeRecord* node = getNode(nodeID);
    if (!node) return false;

    bool foundAlert = false;
    for (uint8_t i = 0; i < packet.readingCount; i++) {
        Reading& r = packet.readings[i];
        r.isAlert = evaluateAlert(r);
        if (r.isAlert) {
            node->latchedAlerts |= alertBit(r.type); // stays set until the user acknowledges it
            foundAlert = true;
        }
    }
    node->lastPacket = packet;
    node->lastSeen = millis();
    logEvent(*node);

    // blank space keeps the log aligned
    Serial.printf("%s DB: Node %d updated & logged (Msg %u)\n",
                  foundAlert ? "[ALERT!]" : "        ", nodeID, packet.messageId);
    return true;
}

bool clearAlertLatch(uint8_t nodeID) {
    MeshLock lock;
    NodeRecord* node = getNode(nodeID);
    if (!node) return false;
    node->latchedAlerts = 0;
    needsPersistence = true;
    saveRequested = true;
    Serial.printf("DB: Alert latch cleared for node %d\n", nodeID);
    return true;
}

bool updateNodeName(uint8_t nodeID, const char* newName) {
    MeshLock lock;
    NodeRecord* node = getNode(nodeID);
    if (!node) return false;
    strlcpy(node->nodeName, newName, sizeof(node->nodeName));
    needsPersistence = true;
    saveRequested = true;
    Serial.printf("DB: Node %d renamed to '%s'\n", nodeID, node->nodeName);
    return true;
}

String getActiveAlertsAsJson() {
    return buildJson([](JsonDocument& doc) {
        JsonArray root = doc.to<JsonArray>();
        for (const NodeRecord& record : networkDatabase) {
            if (record.nodeID != 0 && record.latchedAlerts) nodeRecordToAlertJson(record, root.add<JsonObject>());
        }
    });
}

String getDatabaseForWeb() {
    return buildJson([](JsonDocument& doc) {
        JsonArray root = doc.to<JsonArray>();
        for (const NodeRecord& record : networkDatabase) {
            if (record.nodeID != 0) nodeRecordToWebJson(record, root.add<JsonObject>());
        }
    });
}

String getEventLogAsJson() {
    return buildJson([](JsonDocument& doc) {
        JsonArray root = doc.to<JsonArray>();
        forEachLogEntry(true, [&](const NodeRecord& entry) { nodeRecordToJson(entry, root.add<JsonObject>()); });
    });
}

static void saveDatabaseToFS() {
    JsonDocument db;
    JsonDocument history;
    {
        MeshLock lock;
        JsonArray nodes = db.to<JsonArray>();
        for (const NodeRecord& record : networkDatabase) {
            if (record.nodeID != 0) nodeRecordToJson(record, nodes.add<JsonObject>());
        }
        JsonArray log = history["data"].to<JsonArray>();
        forEachLogEntry(false, [&](const NodeRecord& entry) { nodeRecordToJson(entry, log.add<JsonObject>()); });
        needsPersistence = false;
    }

    if (writeJsonFile(DB_FILE, db) && writeJsonFile(HISTORY_FILE, history)) {
        Serial.println("DB: Database and history backed up to LittleFS.");
    } else {
        needsPersistence = true; // try again next time
    }
}

void serviceDatabase() {
    static unsigned long lastSave = 0;
    if (!needsPersistence) return;
    if (!saveRequested && millis() - lastSave < SAVE_INTERVAL_MS) return;
    saveRequested = false;
    lastSave = millis();
    saveDatabaseToFS();
}
