# Range Sentinel Firmware

> ATTENTION: If you make changes to the schema in some way please update this when it gets merged, so we have a consistent reference.

Data Schema and Persistence

We have a separation between internal persistent data (how the ESP32 saves its state) and Web API data (what the frontend dashboard sees).

# 1. Core Data Structure

The system uses a Tagged Union pattern to separate what is sent over LoRa and what is stored on-device.

### A. MeshPacket
Tailored for LoRa. Contains only the essential sensor data and dynamically packs bytes based on the DataType.

```cpp
typedef enum {
    OTHER               = 0x00, 
    DOOR_SENSOR         = 0x01, // sends open as bool
    MOTION_SENSOR       = 0x02, // sends motion as bool
    BATTERY_SENSOR      = 0x03, // sends voltage as float
    ASSIGNMENT_ID       = 0x04, // sends nodeID as byte
    ASSIGNMENT_MAC      = 0x05, // sends MAC as byte  
    REQUEST_TO_ASSIGN   = 0x06, // sends MAC as byte
    SENSOR_TYPE_ERROR   = 0xFF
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
    bool isAlert;               // evaluated on receipt
};

// what is sent over LoRa
struct MeshPacket {
    uint32_t messageId;
    uint8_t readingCount;
    Reading readings[MAX_SENSORS_PER_PACKET];
};
```

### B. NodeRecord Wraps the packet with metadata that is not sent over radio to save bandwidth. Used for the Viewing node's internal database, LittleFS backups, and as the source data for the Web API.

```cpp
struct NodeRecord {
    uint8_t nodeID;
    MeshPacket lastPacket;
    char nodeName[20];
    uint8_t MACAddress[6];
    unsigned long lastSeen;  // millis() when last heard from; 0 = not since boot
    uint8_t latchedAlerts;   // alertBit(type) of each alert not yet acknowledged
};
```

# 2. Persistent Storage (LittleFS)

We hold two distinct files in Flash memory to ensure system state survives power cycles.

### db_backup.json (Live Status)
Stores the complete, raw state of each active node, including sensitive metadata required for network operations.

Saved at most every 5 minutes after sensor updates, and right away after a rename or acknowledgement.
`latched` is a bitmask: bit 1 = door, bit 2 = motion, bit 3 = battery.

Formatted as a JSON array of objects:

```json
[
  {
    "id": 1,
    "name": "Front Gate",
    "ls": 154200,
    "mId": 42,
    "latched": 0,
    "mac": "AA:BB:CC:11:22:33",
    "sensors": [
      { "type": "door", "val": true, "alert": false },
      { "type": "batt", "val": 3.95, "alert": false }
    ]
  }
]
```

### history_backup.json (Event Log)
Stores the circular buffer history to show an activity feed.

Formatted in JSON as a data array ordered oldest to newest.

```cpp
{
    "data": [
        { 
            "id": 1, 
            "name": "Front Gate", 
            "ls": 150000,
            "mId": 40,
            "latched": 4,
            "mac": "AA:BB:CC:11:22:33",
            "sensors": [
                { "type": "motion", "val": true, "alert": true }
            ]
        }
    ]
}
```

# 3. Web API Endpoints

These endpoints are specifically tailored for the frontend dashboard. They filter out internal metadata (like MAC addresses) and convert raw values into human-readable formats.

### GET /web/nodes (Live Dashboard Data)
Provides the live status of all nodes. Automatically calculates connection status and formats sensor outputs.

```json
[
  {
    "id": 1,
    "name": "Front Gate",
    "type": "sensor",
    "mac": "AA:BB:CC:11:22:33",
    "alert": false,
    "status": "Online",
    "timeAgo": 4200,
    "sensors": [
      { "type": "battery", "value": 97 },
      { "type": "door", "value": "Open" }
    ]
  }
]
```

### GET /web/alerts (Active Notifications)
A minimalist endpoint used by the frontend to poll for unacknowledged alerts. Only returns nodes with latched alerts.

```json
[
  {
    "id": 1,
    "name": "Front Gate",
    "time": 154200,
    "reasons": ["Door Opened", "Low Battery"]
  }
]
```

### POST /web/rename (Update Node Name)
Updates a node's custom name and immediately triggers a database backup to persistent storage.

Params: id (integer), name (string, truncated to 19 chars).

### POST /web/ack (Acknowledge Alert)
Clears the latched alerts of a specific node, removing it from the alerts endpoint.

Params: id (integer).

### GET /web/history (Event Log)
Returns the event log as an array of full records (same format as db_backup.json), newest first.

### POST /web/wifi-password (Change Access Point Password)
Saves the new password to flash and restarts the access point with it about a second later.

Params: password (string, 8 to 63 chars).

# 4. Schema Translation Tables

### A. Internal Persistence Translation (db_backup.json)
| C++ Variable | JSON Key | Type | Description |
| :--- | :--- | :--- | :--- |
| nodeId | id | int | Unique Node ID |
| lastPacket.messageId | mId | int | Message number |
| nodeName | name | string | Custom Name |
| lastSeen | ls | long | Timestamp since booted in milliseconds |
| latchedAlerts | latched | int | Bitmask of alerts not yet cleared |
| MACAddress | mac | string | 6-byte hardware MAC converted to a string |
| type | type | string | Enum converted to string ("door", "motion", "batt", etc.) |
| payload | val | mixed | Raw value (bool, float, or int depending on type) |

### B. Web API Specific Fields (/web/nodes)
| JSON Key | Source / Logic | Description |
| :--- | :--- | :--- |
| type | nodeID == 1 ? "viewing" : "sensor" | Categorizes the node for UI icons |
| mac | MACAddress | MAC formatted as a string |
| alert | latchedAlerts != 0 | True while the node has an unacknowledged alert |
| status | millis() - lastSeen < 300000 | "Online" if seen within 5 minutes, else "Offline" |
| timeAgo | millis() - lastSeen | Milliseconds since last heard from; null if not seen since boot |
| value | batteryPercent() | Battery voltage automatically converted to 0-100% |
| value | asBool ? "Closed" : "Open" | Door state converted to a readable string |