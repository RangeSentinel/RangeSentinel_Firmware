#ifndef WEB_SERVER_H
#define WEB_SERVER_H

/// @brief Starts the WiFi access point, captive DNS and the web server (UI in LittleFS /www, API under /web)
void startNetwork();

/// @brief Handles DNS requests and pending WiFi changes. Call on every loop()
void serviceNetwork();

#endif
