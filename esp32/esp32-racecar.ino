/*
 * ESP32 RaceCar - Split-Control RC Car
 *
 * Two players control one car:
 * - Player 1: Throttle (forward/backward)
 * - Player 2: Steering (left/right)
 *
 * Features:
 * - ESP32 hosts its own WiFi network (Access Point mode)
 * - Users connect directly to the car's WiFi
 * - WebSocket for real-time control
 * - Motor control via L9110S driver
 */

#include <WiFi.h>
#include <ESPmDNS.h>
#include <LittleFS.h>
#include <ESPAsyncWebServer.h>
#include <AsyncWebSocket.h>
#include <ArduinoJson.h>

// =============================================================================
// Configuration
// =============================================================================

// Access Point settings
const char* AP_SSID = "RaceCar";        // WiFi network name
const char* AP_PASSWORD = "racecargo"; // WiFi password (min 8 chars)
const IPAddress AP_IP(192, 168, 4, 1);  // ESP32 IP address
const IPAddress AP_GATEWAY(192, 168, 4, 1);
const IPAddress AP_SUBNET(255, 255, 255, 0);

// mDNS hostname (access via http://racecar.local)
const char* HOSTNAME = "racecar";

// Motor pins (L9110S driver)
#define THROTTLE_FWD_PIN  26  // Motor A - IA (forward) - Changed from 25 (damaged)
#define THROTTLE_BWD_PIN  32  // Motor A - IB (backward)
#define STEERING_LEFT_PIN 27  // Motor B - IA (left)
#define STEERING_RIGHT_PIN 14 // Motor B - IB (right)

// PWM settings
#define PWM_FREQ 5000
#define PWM_RESOLUTION 8  // 8-bit = 0-255

// Soft-start ramping settings (~255ms ramp time - gentler for dual-motor operation)
#define RAMP_STEP 15          // PWM units per update (255/15 = ~17 steps)
#define RAMP_INTERVAL_MS 15   // Time between ramp steps (15ms x 17 steps = ~255ms)

// =============================================================================
// Global Objects
// =============================================================================

AsyncWebServer server(80);
AsyncWebSocket ws("/ws");

// Player tracking
uint32_t throttleClientId = 0;
uint32_t steeringClientId = 0;

// Control values (-1.0 to 1.0)
float throttleValue = 0;
float steeringValue = 0;

// Swap tracking (for spectators on dashboard)
int spectatorSwapsLeft = 3;

// Keep-alive timing
unsigned long lastPingTime = 0;
const unsigned long PING_INTERVAL = 3000;  // Send ping every 3 seconds

// Client cleanup timing (throttled to reduce heap fragmentation)
unsigned long lastCleanupTime = 0;
const unsigned long CLEANUP_INTERVAL = 1000;  // Clean stale clients every 1 second

// Soft-start ramping state
int currentThrottlePWM = 0;
int currentSteeringPWM = 0;
int targetThrottlePWM = 0;
int targetSteeringPWM = 0;
bool throttleForward = true;
bool targetThrottleForward = true;
bool steeringLeft = true;
bool targetSteeringLeft = true;
unsigned long lastRampUpdate = 0;

// =============================================================================
// Motor Control
// =============================================================================

void setupMotors() {
  // Configure PWM on each pin (ESP32 Core 3.x API)
  ledcAttach(THROTTLE_FWD_PIN, PWM_FREQ, PWM_RESOLUTION);
  ledcAttach(THROTTLE_BWD_PIN, PWM_FREQ, PWM_RESOLUTION);
  ledcAttach(STEERING_LEFT_PIN, PWM_FREQ, PWM_RESOLUTION);
  ledcAttach(STEERING_RIGHT_PIN, PWM_FREQ, PWM_RESOLUTION);

  // Ensure motors are stopped
  stopMotors();
}

void stopMotors() {
  ledcWrite(THROTTLE_FWD_PIN, 0);
  ledcWrite(THROTTLE_BWD_PIN, 0);
  ledcWrite(STEERING_LEFT_PIN, 0);
  ledcWrite(STEERING_RIGHT_PIN, 0);
}

void updateMotors() {
  // Convert -1 to 1 range to target PWM values (0-255)
  // This sets the TARGET - actual motor output is handled by rampMotors()

  // Throttle target
  targetThrottlePWM = abs(throttleValue) * 255;
  if (throttleValue > 0.01) {
    targetThrottleForward = true;
  } else if (throttleValue < -0.01) {
    targetThrottleForward = false;
  }
  // If throttleValue is ~0, targetThrottlePWM will be 0, direction doesn't matter

  // Steering target
  targetSteeringPWM = abs(steeringValue) * 255;
  if (steeringValue < -0.01) {
    targetSteeringLeft = true;
  } else if (steeringValue > 0.01) {
    targetSteeringLeft = false;
  }
  // If steeringValue is ~0, targetSteeringPWM will be 0, direction doesn't matter
}

void applyMotorPWM() {
  // Apply current PWM values to motor pins
  // Throttle motor
  if (currentThrottlePWM > 0) {
    if (throttleForward) {
      ledcWrite(THROTTLE_FWD_PIN, currentThrottlePWM);
      ledcWrite(THROTTLE_BWD_PIN, 0);
    } else {
      ledcWrite(THROTTLE_FWD_PIN, 0);
      ledcWrite(THROTTLE_BWD_PIN, currentThrottlePWM);
    }
  } else {
    ledcWrite(THROTTLE_FWD_PIN, 0);
    ledcWrite(THROTTLE_BWD_PIN, 0);
  }

  // Steering motor
  if (currentSteeringPWM > 0) {
    if (steeringLeft) {
      ledcWrite(STEERING_LEFT_PIN, currentSteeringPWM);
      ledcWrite(STEERING_RIGHT_PIN, 0);
    } else {
      ledcWrite(STEERING_LEFT_PIN, 0);
      ledcWrite(STEERING_RIGHT_PIN, currentSteeringPWM);
    }
  } else {
    ledcWrite(STEERING_LEFT_PIN, 0);
    ledcWrite(STEERING_RIGHT_PIN, 0);
  }
}

void rampMotors() {
  // Called from loop() - smoothly ramps current PWM toward target
  unsigned long now = millis();
  if (now - lastRampUpdate < RAMP_INTERVAL_MS) {
    return;  // Not time to update yet
  }
  lastRampUpdate = now;

  // Ramp throttle
  if (throttleForward != targetThrottleForward && currentThrottlePWM > 0) {
    // Direction change requested - must ramp down to 0 first
    currentThrottlePWM = max(0, currentThrottlePWM - RAMP_STEP);
    if (currentThrottlePWM == 0) {
      throttleForward = targetThrottleForward;  // Switch direction when stopped
    }
  } else {
    // Same direction - ramp toward target
    throttleForward = targetThrottleForward;
    if (currentThrottlePWM < targetThrottlePWM) {
      currentThrottlePWM = min(255, currentThrottlePWM + RAMP_STEP);
    } else if (currentThrottlePWM > targetThrottlePWM) {
      currentThrottlePWM = max(0, currentThrottlePWM - RAMP_STEP);
    }
  }

  // Ramp steering
  if (steeringLeft != targetSteeringLeft && currentSteeringPWM > 0) {
    // Direction change requested - must ramp down to 0 first
    currentSteeringPWM = max(0, currentSteeringPWM - RAMP_STEP);
    if (currentSteeringPWM == 0) {
      steeringLeft = targetSteeringLeft;  // Switch direction when stopped
    }
  } else {
    // Same direction - ramp toward target
    steeringLeft = targetSteeringLeft;
    if (currentSteeringPWM < targetSteeringPWM) {
      currentSteeringPWM = min(255, currentSteeringPWM + RAMP_STEP);
    } else if (currentSteeringPWM > targetSteeringPWM) {
      currentSteeringPWM = max(0, currentSteeringPWM - RAMP_STEP);
    }
  }

  // Apply the ramped values to motors
  applyMotorPWM();
}

// =============================================================================
// WebSocket Helpers
// =============================================================================

void sendJson(AsyncWebSocketClient* client, JsonDocument& doc) {
  if (client == nullptr || !client->canSend()) return;
  String output;
  serializeJson(doc, output);
  client->text(output);
}

void broadcastPlayerStatus() {
  StaticJsonDocument<200> doc;
  doc["type"] = "player-status";
  doc["throttleConnected"] = (throttleClientId != 0);
  doc["steeringConnected"] = (steeringClientId != 0);

  String output;
  serializeJson(doc, output);
  ws.textAll(output);
}

void sendJoinSuccess(AsyncWebSocketClient* client, const char* role, bool otherConnected) {
  StaticJsonDocument<200> doc;
  doc["type"] = "join-success";
  doc["role"] = role;
  doc["otherConnected"] = otherConnected;
  sendJson(client, doc);
}

void sendJoinError(AsyncWebSocketClient* client, const char* message) {
  StaticJsonDocument<100> doc;
  doc["type"] = "join-error";
  doc["message"] = message;
  sendJson(client, doc);
}

void sendSwapComplete(AsyncWebSocketClient* client, const char* newRole) {
  StaticJsonDocument<200> doc;
  doc["type"] = "swap-complete";
  doc["newRole"] = newRole;
  sendJson(client, doc);
}

void broadcastSwapComplete() {
  // Notify drivers of their new roles
  AsyncWebSocketClient* throttleClient = ws.client(throttleClientId);
  AsyncWebSocketClient* steeringClient = ws.client(steeringClientId);

  if (throttleClient) {
    sendSwapComplete(throttleClient, "throttle");
  }
  if (steeringClient) {
    sendSwapComplete(steeringClient, "steering");
  }

  // Broadcast updated swap count to all spectators
  StaticJsonDocument<100> doc;
  doc["type"] = "swap-complete";
  doc["swapsLeft"] = spectatorSwapsLeft;
  String output;
  serializeJson(doc, output);
  ws.textAll(output);
}

void sendSwapError(AsyncWebSocketClient* client, const char* message) {
  StaticJsonDocument<100> doc;
  doc["type"] = "swap-error";
  doc["message"] = message;
  sendJson(client, doc);
}

void broadcastReset() {
  // Broadcast reset message to all clients - they should return to dashboard
  StaticJsonDocument<100> doc;
  doc["type"] = "reset";
  String output;
  serializeJson(doc, output);
  ws.textAll(output);
}

void sendOtherConnectedStatus(uint32_t clientId, bool otherConnected) {
  AsyncWebSocketClient* client = ws.client(clientId);
  if (client) {
    StaticJsonDocument<100> doc;
    doc["type"] = "player-status";
    doc["otherConnected"] = otherConnected;
    sendJson(client, doc);
  }
}

// =============================================================================
// WebSocket Handler
// =============================================================================

void onWebSocketEvent(AsyncWebSocket* server, AsyncWebSocketClient* client,
                      AwsEventType type, void* arg, uint8_t* data, size_t len) {

  if (type == WS_EVT_CONNECT) {
    Serial.printf("WebSocket client #%u connected\n", client->id());
  }

  else if (type == WS_EVT_DISCONNECT) {

    // Handle player disconnect
    if (client->id() == throttleClientId) {
      throttleClientId = 0;
      throttleValue = 0;
      updateMotors();
      broadcastPlayerStatus();

      // Notify steering player
      if (steeringClientId != 0) {
        sendOtherConnectedStatus(steeringClientId, false);
      }
    }
    if (client->id() == steeringClientId) {
      steeringClientId = 0;
      steeringValue = 0;
      updateMotors();
      broadcastPlayerStatus();

      // Notify throttle player
      if (throttleClientId != 0) {
        sendOtherConnectedStatus(throttleClientId, false);
      }
    }
  }

  else if (type == WS_EVT_DATA) {
    // Validate data length to prevent crashes
    if (len == 0 || len > 512) return;

    // Parse JSON message
    StaticJsonDocument<200> doc;
    DeserializationError error = deserializeJson(doc, data, len);

    if (error) {
      return;
    }

    const char* msgType = doc["type"];
    if (msgType == nullptr) return;

    // Handle join request
    if (strcmp(msgType, "join") == 0) {
      const char* role = doc["role"];
      if (role == nullptr) return;

      if (strcmp(role, "throttle") == 0) {
        if (throttleClientId == 0) {
          throttleClientId = client->id();
          bool otherConnected = (steeringClientId != 0);
          sendJoinSuccess(client, "throttle", otherConnected);
          broadcastPlayerStatus();

          // Notify steering player
          if (steeringClientId != 0) {
            sendOtherConnectedStatus(steeringClientId, true);
          }
        } else {
          sendJoinError(client, "Throttle role already taken!");
        }
      }
      else if (strcmp(role, "steering") == 0) {
        if (steeringClientId == 0) {
          steeringClientId = client->id();
          bool otherConnected = (throttleClientId != 0);
          sendJoinSuccess(client, "steering", otherConnected);
          broadcastPlayerStatus();

          // Notify throttle player
          if (throttleClientId != 0) {
            sendOtherConnectedStatus(throttleClientId, true);
          }
        } else {
          sendJoinError(client, "Steering role already taken!");
        }
      }
    }

    // Handle throttle input
    else if (strcmp(msgType, "throttle-input") == 0) {
      if (client->id() == throttleClientId) {
        throttleValue = doc["value"].as<float>();
        updateMotors();
      }
    }

    // Handle steering input
    else if (strcmp(msgType, "steering-input") == 0) {
      if (client->id() == steeringClientId) {
        steeringValue = doc["value"].as<float>();
        updateMotors();
      }
    }

    // Handle swap request (from spectators on dashboard)
    else if (strcmp(msgType, "swap-request") == 0) {
      // Check if both players are connected
      if (throttleClientId == 0 || steeringClientId == 0) {
        sendSwapError(client, "Both players must be connected to swap!");
        return;
      }

      // Check if swaps remaining
      if (spectatorSwapsLeft <= 0) {
        sendSwapError(client, "No swaps remaining!");
        return;
      }

      // Perform the swap
      spectatorSwapsLeft--;

      // Swap client IDs
      uint32_t tempId = throttleClientId;
      throttleClientId = steeringClientId;
      steeringClientId = tempId;

      // Reset inputs
      throttleValue = 0;
      steeringValue = 0;
      updateMotors();

      // Notify everyone
      broadcastSwapComplete();
    }

    // Handle reset request (soft reset - no reboot)
    else if (strcmp(msgType, "reset-request") == 0) {
      // Reset swap count
      spectatorSwapsLeft = 3;

      // Clear player assignments
      throttleClientId = 0;
      steeringClientId = 0;

      // Stop motors
      throttleValue = 0;
      steeringValue = 0;
      updateMotors();

      // Tell all clients to return to dashboard
      broadcastReset();

      // Broadcast updated player status
      broadcastPlayerStatus();
    }
  }
}

// =============================================================================
// WiFi Setup - Access Point Mode
// =============================================================================

void setupWiFi() {
  // Set WiFi mode to Access Point
  WiFi.mode(WIFI_AP);

  // Start the Access Point with max 8 clients (default is 4, too few for 4 users + reconnects)
  // Parameters: SSID, password, channel, hidden, max_connection
  if (!WiFi.softAP(AP_SSID, AP_PASSWORD, 1, 0, 8)) {
    delay(3000);
    ESP.restart();
  }

  // Small delay to let AP initialize
  delay(100);

  // Configure static IP for AP
  WiFi.softAPConfig(AP_IP, AP_GATEWAY, AP_SUBNET);

  // Disable WiFi power saving to prevent disconnections
  WiFi.setSleep(false);
}

// =============================================================================
// Web Server Setup
// =============================================================================

void setupWebServer() {
  // Initialize LittleFS
  if (!LittleFS.begin(true)) {
    return;
  }

  // Serve main pages
  server.on("/", HTTP_GET, [](AsyncWebServerRequest* request) {
    request->send(LittleFS, "/index.html", "text/html");
  });

  server.on("/driver", HTTP_GET, [](AsyncWebServerRequest* request) {
    request->send(LittleFS, "/driver.html", "text/html");
  });

  server.on("/driver.html", HTTP_GET, [](AsyncWebServerRequest* request) {
    request->send(LittleFS, "/driver.html", "text/html");
  });

  // Serve static files from LittleFS (CSS, etc.)
  server.serveStatic("/css/", LittleFS, "/css/");

  // Reboot endpoint
  server.on("/reboot", HTTP_GET, [](AsyncWebServerRequest* request) {
    request->send(200, "text/html",
      "<!DOCTYPE html><html><head><meta name='viewport' content='width=device-width,initial-scale=1'>"
      "<style>body{font-family:sans-serif;text-align:center;padding:50px;background:#1a1a2e;color:#fff;}"
      "h1{color:#4ecca3;}</style></head><body>"
      "<h1>Rebooting...</h1>"
      "<p>The car is restarting. Reconnect to the WiFi network in a few seconds.</p>"
      "</body></html>");

    delay(1000);
    ESP.restart();
  });

  // Status endpoint
  server.on("/status", HTTP_GET, [](AsyncWebServerRequest* request) {
    StaticJsonDocument<256> doc;
    doc["hostname"] = HOSTNAME;
    doc["ip"] = WiFi.softAPIP().toString();
    doc["ssid"] = AP_SSID;
    doc["connectedClients"] = WiFi.softAPgetStationNum();
    doc["throttleConnected"] = (throttleClientId != 0);
    doc["steeringConnected"] = (steeringClientId != 0);

    String output;
    serializeJson(doc, output);
    request->send(200, "application/json", output);
  });

  // WebSocket handler
  ws.onEvent(onWebSocketEvent);
  server.addHandler(&ws);

  // Start server
  server.begin();
}

// =============================================================================
// mDNS Setup
// =============================================================================

void setupMDNS() {
  if (MDNS.begin(HOSTNAME)) {
    MDNS.addService("http", "tcp", 80);
  }
}

// =============================================================================
// Main Setup & Loop
// =============================================================================

void setup() {
  // Built-in LED for status indication
  pinMode(2, OUTPUT);

  // Blink LED to show code is running
  for (int i = 0; i < 3; i++) {
    digitalWrite(2, HIGH);
    delay(200);
    digitalWrite(2, LOW);
    delay(200);
  }

  // Initialize motors (stopped)
  setupMotors();

  // Start WiFi Access Point
  setupWiFi();

  // LED on solid = WiFi started successfully
  digitalWrite(2, HIGH);

  // Start mDNS
  setupMDNS();

  // Start web server
  setupWebServer();
}

void loop() {
  unsigned long now = millis();

  // Throttled cleanup - only run every CLEANUP_INTERVAL ms
  // Running every loop causes heap fragmentation and crashes
  if (now - lastCleanupTime >= CLEANUP_INTERVAL) {
    lastCleanupTime = now;
    ws.cleanupClients(8);  // Keep up to 8 clients, clean extras
  }

  // Smooth motor ramping (handles soft-start)
  rampMotors();

  // Yield to WiFi/system tasks - prevents watchdog resets
  yield();
  delay(1);
}
