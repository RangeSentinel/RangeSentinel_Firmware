#include "shared_types.h"

#define HEADER_SIZE 5 // messageId[4] + readingCount[1]

// How each reading type is named in JSON and how many payload bytes it uses on the wire.
struct TypeInfo {
    DataType type;
    const char* name;
    uint8_t size;
};

static const TypeInfo TYPES[] = {
    {OTHER,             "other",      0},
    {DOOR_SENSOR,       "door",       1},
    {MOTION_SENSOR,     "motion",     1},
    {BATTERY_SENSOR,    "batt",       4},
    {ASSIGNMENT_ID,     "assign_id",  1},
    {ASSIGNMENT_MAC,    "assign_mac", 6},
    {REQUEST_TO_ASSIGN, "req_assign", 6},
    {SENSOR_TYPE_ERROR, "error",      1},
};

static const TypeInfo* typeInfo(DataType type) {
    for (const TypeInfo& info : TYPES) {
        if (info.type == type) return &info;
    }
    return nullptr;
}

static const TypeInfo* typeInfo(const char* name) {
    for (const TypeInfo& info : TYPES) {
        if (strcmp(info.name, name) == 0) return &info;
    }
    return nullptr;
}

size_t serializePacket(const MeshPacket& packet, uint8_t* buffer, size_t maxLen) {
    if (packet.readingCount > MAX_SENSORS_PER_PACKET || maxLen < HEADER_SIZE) return 0;

    memcpy(buffer, &packet.messageId, 4);
    buffer[4] = packet.readingCount;
    size_t cursor = HEADER_SIZE;

    for (uint8_t i = 0; i < packet.readingCount; i++) {
        const Reading& r = packet.readings[i];
        const TypeInfo* info = typeInfo(r.type);
        if (!info || cursor + 1 + info->size > maxLen) return 0;

        buffer[cursor++] = (uint8_t)r.type;
        memcpy(&buffer[cursor], &r.payload, info->size); // every union member starts at offset 0
        cursor += info->size;
    }
    return cursor;
}

bool deserializePacket(const uint8_t* buffer, size_t len, MeshPacket& packet) {
    packet = {};
    if (len < HEADER_SIZE) return false;

    memcpy(&packet.messageId, buffer, 4);
    packet.readingCount = buffer[4];
    if (packet.readingCount > MAX_SENSORS_PER_PACKET) return false;
    size_t cursor = HEADER_SIZE;

    for (uint8_t i = 0; i < packet.readingCount; i++) {
        if (cursor >= len) return false;
        Reading& r = packet.readings[i];
        r.type = (DataType)buffer[cursor++];

        const TypeInfo* info = typeInfo(r.type);
        if (!info || cursor + info->size > len) return false;
        memcpy(&r.payload, &buffer[cursor], info->size);
        cursor += info->size;

        if (r.type == DOOR_SENSOR || r.type == MOTION_SENSOR) {
            r.payload.asBool = r.payload.asByte != 0; // normalize any non-zero byte to true
        }
    }
    return true;
}

const Reading* findReading(const MeshPacket& packet, DataType type) {
    for (uint8_t i = 0; i < packet.readingCount && i < MAX_SENSORS_PER_PACKET; i++) {
        if (packet.readings[i].type == type) return &packet.readings[i];
    }
    return nullptr;
}

String macToString(const uint8_t* mac) {
    char buffer[18];
    snprintf(buffer, sizeof(buffer), "%02X:%02X:%02X:%02X:%02X:%02X",
             mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    return String(buffer);
}

static void macFromString(const char* str, uint8_t* mac) {
    if (sscanf(str, "%hhx:%hhx:%hhx:%hhx:%hhx:%hhx",
               &mac[0], &mac[1], &mac[2], &mac[3], &mac[4], &mac[5]) != 6) {
        memset(mac, 0, 6);
    }
}

int batteryPercent(float voltage) {
    // Li-ion range: 4.2V (100%) down to 3.2V (0%). TODO: account for non-linear discharge
    return constrain((int)((voltage - 3.2f) / (4.2f - 3.2f) * 100), 0, 100);
}

void nodeRecordToAlertJson(const NodeRecord& record, JsonObject obj) {
    obj["id"] = record.nodeID;
    obj["name"] = (const char*)record.nodeName; // cast so ArduinoJson copies instead of storing a pointer
    obj["time"] = record.lastSeen;

    JsonArray reasons = obj["reasons"].to<JsonArray>();
    if (record.latchedAlerts & alertBit(DOOR_SENSOR))    reasons.add("Door Opened");
    if (record.latchedAlerts & alertBit(MOTION_SENSOR))  reasons.add("Motion Detected");
    if (record.latchedAlerts & alertBit(BATTERY_SENSOR)) reasons.add("Low Battery");
}

void nodeRecordToWebJson(const NodeRecord& record, JsonObject obj) {
    obj["id"] = record.nodeID;
    obj["name"] = (const char*)record.nodeName;
    obj["type"] = (record.nodeID == VIEWER_ID) ? "viewing" : "sensor";
    obj["mac"] = macToString(record.MACAddress);
    obj["alert"] = record.latchedAlerts != 0;

    bool seen = record.lastSeen != 0;
    unsigned long age = millis() - record.lastSeen;
    obj["status"] = (seen && age < ONLINE_TIMEOUT_MS) ? "Online" : "Offline";
    if (seen) {
        obj["timeAgo"] = age;
    } else {
        obj["timeAgo"] = nullptr;
    }

    JsonArray sensors = obj["sensors"].to<JsonArray>();
    for (uint8_t i = 0; i < record.lastPacket.readingCount; i++) {
        const Reading& r = record.lastPacket.readings[i];
        if (r.type == BATTERY_SENSOR) {
            JsonObject s = sensors.add<JsonObject>();
            s["type"] = "battery";
            s["value"] = batteryPercent(r.payload.asFloat);
        } else if (r.type == DOOR_SENSOR) {
            JsonObject s = sensors.add<JsonObject>();
            s["type"] = "door";
            s["value"] = r.payload.asBool ? "Closed" : "Open";
        } else if (r.type == MOTION_SENSOR) {
            JsonObject s = sensors.add<JsonObject>();
            s["type"] = "motion";
            s["value"] = r.payload.asBool;
        }
    }
}

void nodeRecordToJson(const NodeRecord& record, JsonObject obj) {
    obj["id"] = record.nodeID;
    obj["name"] = (const char*)record.nodeName;
    obj["ls"] = record.lastSeen;
    obj["mId"] = record.lastPacket.messageId;
    obj["latched"] = record.latchedAlerts;
    obj["mac"] = macToString(record.MACAddress);

    JsonArray sensors = obj["sensors"].to<JsonArray>();
    for (uint8_t i = 0; i < record.lastPacket.readingCount; i++) {
        const Reading& r = record.lastPacket.readings[i];
        const TypeInfo* info = typeInfo(r.type);
        JsonObject s = sensors.add<JsonObject>();
        s["type"] = info ? info->name : "other";
        s["alert"] = r.isAlert;

        switch (r.type) {
            case DOOR_SENSOR:
            case MOTION_SENSOR:     s["val"] = r.payload.asBool; break;
            case BATTERY_SENSOR:    s["val"] = r.payload.asFloat; break;
            case ASSIGNMENT_ID:
            case SENSOR_TYPE_ERROR: s["val"] = r.payload.asByte; break;
            case ASSIGNMENT_MAC:
            case REQUEST_TO_ASSIGN: s["val"] = macToString(r.payload.asMAC); break;
            default: break;
        }
    }
}

void jsonToNodeRecord(JsonObjectConst obj, NodeRecord& record) {
    record = {};
    record.nodeID = obj["id"] | 0;
    record.lastSeen = obj["ls"] | 0UL;
    record.lastPacket.messageId = obj["mId"] | 0UL;
    record.latchedAlerts = obj["latched"] | 0;
    strlcpy(record.nodeName, obj["name"] | "Unknown", sizeof(record.nodeName));
    macFromString(obj["mac"] | "", record.MACAddress);

    uint8_t count = 0;
    for (JsonObjectConst s : obj["sensors"].as<JsonArrayConst>()) {
        if (count >= MAX_SENSORS_PER_PACKET) break;
        Reading& r = record.lastPacket.readings[count++];
        const TypeInfo* info = typeInfo(s["type"] | "other");
        r.type = info ? info->type : OTHER;
        r.isAlert = s["alert"] | false;

        switch (r.type) {
            case DOOR_SENSOR:
            case MOTION_SENSOR:     r.payload.asBool = s["val"] | false; break;
            case BATTERY_SENSOR:    r.payload.asFloat = s["val"] | 0.0f; break;
            case ASSIGNMENT_ID:
            case SENSOR_TYPE_ERROR: r.payload.asByte = s["val"] | 0; break;
            case ASSIGNMENT_MAC:
            case REQUEST_TO_ASSIGN: macFromString(s["val"] | "", r.payload.asMAC); break;
            default: break;
        }
    }
    record.lastPacket.readingCount = count;
}
