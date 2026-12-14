#ifndef SHARED_TYPES_H
#define SHARED_TYPES_H

#include <Arduino.h>
#include <ArduinoJson.h>

#define MAX_SENSORS_PER_PACKET  4
#define BATTERY_THRESHOLD       3.4     // volts; a battery reading below this raises an alert
#define ONLINE_TIMEOUT_MS       300000  // a node not heard from in 5 minutes is reported offline
#define UNASSIGNED_ID           254     // mesh address used by sensors waiting for an ID
#define VIEWER_ID               1       // mesh address of the viewing node

typedef uint8_t MacAddress[6];

// what kind of data a reading carries
typedef enum {
    // --- DEFAULT ---
    OTHER               = 0x00,
    SENSOR_TYPE_ERROR   = 0xFF,

    // --- SENSOR ---
    DOOR_SENSOR         = 0x01, // sends closed as bool
    MOTION_SENSOR       = 0x02, // sends motion as bool
    BATTERY_SENSOR      = 0x03, // sends voltage as float

    // --- COMM ---
    ASSIGNMENT_ID       = 0x04, // sends nodeID as byte
    ASSIGNMENT_MAC      = 0x05, // sends MAC as 6 bytes
    REQUEST_TO_ASSIGN   = 0x06  // sends MAC as 6 bytes
} DataType;

// payload holder
typedef union {
    bool asBool;
    float asFloat;
    uint8_t asByte;
    MacAddress asMAC;
} Data;

// single sensor event
struct Reading {
    DataType type;              // format identifier
    Data payload;               // actual data
    bool isAlert;               // not sent; evaluated when received
};

// what is sent over LoRa
struct MeshPacket {
    uint32_t messageId;
    uint8_t readingCount;
    Reading readings[MAX_SENSORS_PER_PACKET];
};

// metadata not sent over radio (stored in the viewing node)
struct NodeRecord {
    uint8_t nodeID;             // 0 means the slot is empty
    MeshPacket lastPacket;
    char nodeName[20];
    MacAddress MACAddress;
    unsigned long lastSeen;     // millis() when last heard from; 0 = not since boot
    uint8_t latchedAlerts;      // alertBit() of each alert type not yet acknowledged by the user
};

/// @brief Bit used in NodeRecord::latchedAlerts for an alerting reading type (door, motion, battery)
inline uint8_t alertBit(DataType type) { return 1u << (type & 0x07); }

/// @brief Converts a MeshPacket into a compact byte array for LoRa transmission
/// @return The number of bytes written, or 0 if the packet is invalid or does not fit
size_t serializePacket(const MeshPacket& packet, uint8_t* buffer, size_t maxLen);

/// @brief Reconstructs a MeshPacket from raw bytes received over LoRa
/// @return True if the whole packet parsed and is well formed
bool deserializePacket(const uint8_t* buffer, size_t len, MeshPacket& packet);

/// @brief Returns the first reading of the given type in the packet, or nullptr if there is none
const Reading* findReading(const MeshPacket& packet, DataType type);

/// @brief Converts a NodeRecord into a simple JSON object for active alerts
void nodeRecordToAlertJson(const NodeRecord& record, JsonObject obj);

/// @brief Converts a NodeRecord into a simplified JSON object for the web UI
void nodeRecordToWebJson(const NodeRecord& record, JsonObject obj);

/// @brief Converts a NodeRecord into a full JSON object for persistent storage and history
void nodeRecordToJson(const NodeRecord& record, JsonObject obj);

/// @brief Rebuilds a NodeRecord from JSON written by nodeRecordToJson()
void jsonToNodeRecord(JsonObjectConst obj, NodeRecord& record);

/// @brief Formats a 6-byte MAC as "AA:BB:CC:11:22:33"
String macToString(const uint8_t* mac);

/// @brief Converts a Li-ion cell voltage into an approximate 0-100 charge percentage
int batteryPercent(float voltage);

#endif
