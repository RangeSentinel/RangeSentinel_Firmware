#ifndef HARDWARE_MANAGER_H
#define HARDWARE_MANAGER_H

#include "pins.h"
#include <Arduino.h>

#define RADIO_FREQUENCY_MHZ 915.0
#define RADIO_POWER         10  // TX power: 5 to 23 dBm

extern uint8_t nodeID; // this node's mesh address (UNASSIGNED_ID until a sensor is assigned)

// --- SCREEN ---
/// @brief Turns on the screen and shows the boot page
void setupScreen();

/// @brief Draws the main page with up-to-date data
void updateScreen();

// --- RADIO ---
/// @brief Resets and configures the LoRa radio and starts the mesh manager
/// @param address This node's mesh address
void setupRadio(uint8_t address);

/// @brief Viewer: FreeRTOS task that receives packets forever and updates the database
void receiverListen(void* pvParameters);

/// @brief Sensor: handles one incoming packet if available. Call on every loop()
void sensorListen();

/// @brief Sensor: broadcasts a request for the viewer to assign this node an ID
void sendRequestAssignment();

/// @brief Sensor: sends the battery voltage and door state to the viewer
/// @return True if the viewer acknowledged the message
bool sendStatus(bool doorClosed);

// --- MISC ---
/// @brief Reads this board's WiFi station MAC address into mac[6]
void readOwnMac(uint8_t* mac);

/// @brief Measures the battery voltage
float getBatteryVoltage();

#endif
