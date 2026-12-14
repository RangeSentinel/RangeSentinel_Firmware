#ifndef DATABASE_MANAGER_H
#define DATABASE_MANAGER_H

/* The node database is shared between the radio task (core 0), the web server task and loop().
 * Everything in database_manager.cpp takes meshMutex itself, so callers outside this module
 * never need to lock. Inside it, hold a MeshLock for any access to the shared arrays. */

#include "shared_types.h"

#define MAX_NODES 10        // node IDs run 1..MAX_NODES; the viewer is always VIEWER_ID
#define MAX_LOG_ENTRIES 50

extern size_t numNodesInNetwork; // highest node ID handed out so far

/// @brief Creates the mutex, mounts LittleFS and restores any saved database and history
/// @return False if LittleFS could not be mounted
bool initDatabase();

/// @brief Creates the viewer's own record on first boot and refreshes its battery reading
void updateViewerRecord();

/// @brief Returns the ID already held by this MAC, or adds a new node and returns its ID
/// @param mac MAC address of the node requesting an ID
/// @param request The packet that carried the request, stored as the node's first event
/// @return The node's ID, or 0 if the network is full
uint8_t registerNode(const uint8_t* mac, const MeshPacket& request);

/// @brief Stores an incoming packet from an assigned node, evaluates alerts and logs the event
/// @return False if no node with that ID is known
bool updateDatabase(MeshPacket packet, uint8_t nodeID);

/// @brief Acknowledges (clears) the latched alerts of a node
/// @return False if no node with that ID is known
bool clearAlertLatch(uint8_t nodeID);

/// @brief Gives a node a custom name (truncated to fit NodeRecord::nodeName)
/// @return False if no node with that ID is known
bool updateNodeName(uint8_t nodeID, const char* newName);

/// @brief JSON array of nodes with unacknowledged alerts, for the web UI
String getActiveAlertsAsJson();

/// @brief JSON array of all nodes in web-friendly form
String getDatabaseForWeb();

/// @brief JSON array of the event log, newest first
String getEventLogAsJson();

/// @brief Saves changes to LittleFS when due. Call regularly from loop(): user edits are saved
/// right away, sensor updates at most every 5 minutes to limit flash wear.
void serviceDatabase();

#endif
